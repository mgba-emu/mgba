/* Copyright (c) 2026 eonlynx
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include <mgba/internal/gblink.h>

#include <mgba/internal/gb/gb.h>
#include <mgba/internal/gb/io.h>
#include <mgba/internal/gb/sio.h>

// GB side of the cable.
//
// Both clock roles are supported through the same driver:
//
//   - GB external-clock slave (SC bit 0 = 0) with GBA master: the core does
//     not shift anything by itself.  The driver records the byte the GB wants
//     to send, marks itself armed, and completes (SB + serial IRQ) only when
//     the GBA has clocked it.
//   - GB internal-clock master (SC bit 0 = 1) with GBA slave: when the GBA has
//     an external-clock transfer armed (START active), the GB transfer clocks
//     the real byte exchange through the bridge: the GB receives the GBA's
//     preloaded SIODATA8 byte, the GBA receives the GB SB byte, and the GBA
//     thread completes its transfer (START clear + serial IRQ).  If the GBA is
//     in between transfers, the GB master waits briefly for the next arm
//     instead of falling back to the discovery probe.
//
// During the very first handshake the GB also probes the link as the clock
// master (SC bit 0 = 1) without a GBA slave armed.  If the GBA is not
// configured as an external-clock slave, that probe keeps the historical local
// completion with the GBA latch and publishes the probe byte for a GBA master
// still discovering.  This preserves the vanilla discovery path unchanged.

#define GB_GB_LINK_POLL_CYCLES 256
// Behave like an unplugged cable if the GBA never clocks.  Keep this well above
// the GBA's flash-save and menu-transition pauses: a 2 s timeout cleared the
// armed byte while the GBA was still initialising the trade menu, which made
// the two sides lose one byte per timeout.  60 s is only a last-resort cable
// check; the games' own link timeouts remain the protocol timers.
#define GB_GB_LINK_TIMEOUT_CYCLES (4194304u * 60u)

static void _gbGBLinkComplete(struct GBSIOGBLinkDriver* link, uint8_t received) {
	struct GBSIO* sio = link->d.p;
	struct GB* gb = sio->p;
	link->waiting = false;
	link->waitingForGbaSlave = false;
	// A master probe publishes SB so the GBA can see it, but it is not a
	// slave arm.  Clear the armed flag here as well so the GBA does not
	// consume a stale probe byte as if it were a real answer.
	GBLinkBridgeArm(link->bridge, false);
	mTimingDeschedule(&gb->timing, &link->event);
	// Cancel the shift window the core may have scheduled for an internal
	// clock transfer, and finish the byte here.
	sio->remainingBits = 0;
	sio->pendingSB = 0xFF;
	gb->memory.io[GB_REG_SB] = received;
	gb->memory.io[GB_REG_SC] = GBRegisterSCClearEnable(gb->memory.io[GB_REG_SC]);
	gb->memory.io[GB_REG_IF] |= 1 << GB_IRQ_SIO;
	GBUpdateIRQs(gb);
	static unsigned doneLog;
	if (received != 0xFE || (++doneLog & 0xFFF) == 0) {
		mLOG(GB_SIO, DEBUG, "GBLink GB done recv=%02X gb=%u gba=%u", received,
		     GBLinkBridgeGbCount(link->bridge), GBLinkBridgeGbaCount(link->bridge));
		doneLog++;
	}
}

static void _gbGBLinkPoll(struct mTiming* timing, void* context, uint32_t cyclesLate) {
	UNUSED(cyclesLate);
	struct GBSIOGBLinkDriver* link = context;
	uint8_t received;
	if ((!link->waiting && !link->waitingForGbaSlave) || !link->d.p) {
		return;
	}
	struct GB* gb = link->d.p->p;
	if (gb) {
		GBLinkBridgeSetGbTime(link->bridge, mTimingCurrentTime(&gb->timing));
	}

	if (link->waitingForGbaSlave) {
		if (GBLinkBridgeGbMasterExchange(link->bridge, link->sb, &received)) {
			mLOG(GB_SIO, DEBUG, "GBLink GB master exchange sent=%02X recv=%02X count=%u",
			     link->sb, received, GBLinkBridgeGbaSlaveCount(link->bridge));
			_gbGBLinkComplete(link, received);
			return;
		}
		if (!GBLinkBridgeGbaSlaveConfigured(link->bridge)) {
			// GBA left external-clock slave mode while we were waiting:
			// restore the historical discovery probe completion.
			_gbGBLinkComplete(link, GBLinkBridgeGbaLatch(link->bridge));
			GBLinkBridgeSetGbSb(link->bridge, link->sb);
			GBLinkBridgeArm(link->bridge, true);
			return;
		}
		link->waited += GB_GB_LINK_POLL_CYCLES;
		if (link->waited > GB_GB_LINK_TIMEOUT_CYCLES) {
			mLOG(GB_SIO, DEBUG, "GBLink GB master timeout waiting for GBA slave sb=%02X gbaSlave=%u",
			     link->sb, GBLinkBridgeGbaSlaveCount(link->bridge));
			_gbGBLinkComplete(link, 0xFF);
			return;
		}
		mTimingSchedule(timing, &link->event, GB_GB_LINK_POLL_CYCLES);
		return;
	}

	if (GBLinkBridgeGbFinish(link->bridge, link->waitForGba, &received)) {
		_gbGBLinkComplete(link, received);
		return;
	}
	link->waited += GB_GB_LINK_POLL_CYCLES;
	if (link->waited > GB_GB_LINK_TIMEOUT_CYCLES) {
		mLOG(GB_SIO, DEBUG, "GBLink GB timeout wait=%u gba=%u waited=%lu sb=%02X",
		     link->waitForGba, GBLinkBridgeGbaCount(link->bridge), (unsigned long) link->waited, link->sb);
		GBLinkBridgeArm(link->bridge, false);
		_gbGBLinkComplete(link, 0xFF);
		return;
	}
	mTimingSchedule(timing, &link->event, GB_GB_LINK_POLL_CYCLES);
}

static void _gbGBLinkWriteSB(struct GBSIODriver* driver, uint8_t value) {
	struct GBSIOGBLinkDriver* link = (struct GBSIOGBLinkDriver*) driver;
	link->sb = value;
	GBLinkBridgeSetGbSb(link->bridge, value);
	// The trade-start actions are the interesting ones: log them every time
	// they change so a log shows exactly when Crystal enters (and leaves)
	// CheckLinkTimeout_Gen2.
	{
		static uint8_t lastAction;
		if ((value == 0x75 || value == 0x76 || value == 0xFD) && value != lastAction) {
			mLOG(GB_SIO, DEBUG, "GBLink GB action sb=%02X", value);
		}
		if (value == 0x75 || value == 0x76 || value == 0xFD) {
			lastAction = value;
		} else if (lastAction && value == 0xFE) {
			lastAction = value;
		}
	}
	static unsigned logCount;
	if ((++logCount & 0x3FF) == 0) {
		mLOG(GB_SIO, DEBUG, "GBLink GB sb=%02X", value);
	}
}

static uint8_t _gbGBLinkWriteSC(struct GBSIODriver* driver, uint8_t value) {
	struct GBSIOGBLinkDriver* link = (struct GBSIOGBLinkDriver*) driver;
	struct GBSIO* sio = link->d.p;
	struct GB* gb = sio->p;
	bool enabled = GBRegisterSCIsEnable(value);
	static unsigned scLog;

	if (enabled) {
		scLog++;
		if ((scLog & 0x3FF) == 0) {
			mLOG(GB_SIO, DEBUG, "GBLink GB %s sc=%02X sb=%02X",
			     GBRegisterSCIsShiftClock(value) ? "master" : "slave ", value, link->sb);
		}
	}

	if (enabled && GBRegisterSCIsShiftClock(value)) {
		uint8_t gbaRx;
		GBLinkBridgeSetGbTime(link->bridge, mTimingCurrentTime(&gb->timing));
		// First try the real GB-master -> GBA-slave exchange.  It is only
		// possible when the GBA has armed an external-clock transfer.
		if (GBLinkBridgeGbMasterExchange(link->bridge, link->sb, &gbaRx)) {
			mTimingDeschedule(&gb->timing, &sio->event);
			mLOG(GB_SIO, DEBUG, "GBLink GB master exchange sent=%02X recv=%02X count=%u",
			     link->sb, gbaRx, GBLinkBridgeGbaSlaveCount(link->bridge));
			_gbGBLinkComplete(link, gbaRx);
			return 0;
		}
		if (GBLinkBridgeGbaSlaveConfigured(link->bridge)) {
			// The GBA is configured as an external-clock slave but is
			// between transfers (software has not re-armed START yet).
			// Poll for the next arm so we do not lose/corrupt the byte with
			// the legacy discovery probe completion.
			mTimingDeschedule(&gb->timing, &sio->event);
			sio->remainingBits = 0;
			link->waiting = false;
			GBLinkBridgeArm(link->bridge, false);
			link->waitingForGbaSlave = true;
			link->waited = 0;
			mTimingDeschedule(&gb->timing, &link->event);
			mTimingSchedule(&gb->timing, &link->event, GB_GB_LINK_POLL_CYCLES);
			static unsigned waitSlaveLog;
			if ((++waitSlaveLog & 0x3FF) == 0) {
				mLOG(GB_SIO, DEBUG, "GBLink GB master waiting for GBA slave sb=%02X", link->sb);
			}
			return 0;
		}

		// Legacy discovery probe path (GBA not in external-clock slave mode):
		// complete locally with the GBA latch, then leave the probe byte
		// pending for the GBA master's next clock.  It is not a slave wait:
		// the GB must not wait for the GBA to finish this transfer, so only
		// the byte is offered and the completion IRQ has already happened.
		// A GBA past discovery sees 0x01/0x02 here and a GBA still
		// discovering sees the probe on its next slot.
		mLOG(GB_SIO, DEBUG, "GBLink GB probe sc=%02X sb=%02X", value, link->sb);
		mTimingDeschedule(&gb->timing, &sio->event);
		_gbGBLinkComplete(link, GBLinkBridgeGbaLatch(link->bridge));
		GBLinkBridgeSetGbSb(link->bridge, link->sb);
		GBLinkBridgeArm(link->bridge, true);
	} else if (enabled) {
		// The GB is the external-clock slave: arm and wait for the GBA.
		mTimingDeschedule(&gb->timing, &sio->event);
		sio->remainingBits = 0;
		GBLinkBridgeSetGbTime(link->bridge, mTimingCurrentTime(&gb->timing));
		link->waitingForGbaSlave = false;
		link->waitForGba = GBLinkBridgeArmWithCount(link->bridge, link->sb) + 1;
		link->waited = 0;
		link->waiting = true;
		static unsigned armLog;
		if (++armLog < 32 || (armLog & 0xFF) == 0) {
			mLOG(GB_SIO, DEBUG, "GBLink GB arm sb=%02X wait=%u gba=%u",
			     link->sb, link->waitForGba, GBLinkBridgeGbaCount(link->bridge));
		}
		mTimingDeschedule(&gb->timing, &link->event);
		mTimingSchedule(&gb->timing, &link->event, GB_GB_LINK_POLL_CYCLES);
	} else if (link->waiting || link->waitingForGbaSlave) {
		link->waiting = false;
		link->waitingForGbaSlave = false;
		GBLinkBridgeArm(link->bridge, false);
		mTimingDeschedule(&gb->timing, &link->event);
	}
	return 0;
}

static void _gbGBLinkDeinit(struct GBSIODriver* driver) {
	struct GBSIOGBLinkDriver* link = (struct GBSIOGBLinkDriver*) driver;
	if (link->waiting || link->waitingForGbaSlave) {
		struct GB* gb = link->d.p ? link->d.p->p : NULL;
		link->waiting = false;
		link->waitingForGbaSlave = false;
		GBLinkBridgeArm(link->bridge, false);
		if (gb) {
			mTimingDeschedule(&gb->timing, &link->event);
		}
	}
	GBLinkBridgeReset(link->bridge);
}

void GBSIOGBLinkDriverCreate(struct GBSIOGBLinkDriver* driver, struct GBLinkBridge* bridge) {
	memset(driver, 0, sizeof(*driver));
	driver->d.deinit = _gbGBLinkDeinit;
	driver->d.writeSB = _gbGBLinkWriteSB;
	driver->d.writeSC = _gbGBLinkWriteSC;
	driver->bridge = bridge;
	driver->event.context = driver;
	driver->event.name = "GB GB Link";
	driver->event.callback = _gbGBLinkPoll;
	driver->event.priority = 0x40;
}
