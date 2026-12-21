/* Copyright (c) 2026 eonlynx
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include <mgba/internal/gblink.h>

#include <mgba/internal/gba/gba.h>
#include <mgba/internal/gba/io.h>
#include <mgba/internal/gba/sio.h>

// GBA side of the cable.
//
// The GBA can drive normal 8-bit SIO with either clock source:
//   - internal clock (master): every transfer it starts has to be completed
//     here.  The byte it sends is latched for the GB, and the byte it receives
//     is whatever the GB wrote to SB and armed.
//   - external clock (slave): the GB master clocks the cable.  The transfer
//     is armed with START and the byte preloaded in SIODATA8, and stays
//     pending until the GB side completes the exchange through the bridge.
//     A light polling event on the GBA timeline then clears START, writes the
//     received byte and raises IRQ_SIO like the hardware serial controller.
//
// 8 bits at the GBA's normal-mode rate is well under 1 ms; the reference
// implementations pace themselves externally (VCOUNT/timer), so completing a
// few hundred cycles after the start is both accurate and safe.  The slave
// polling event is also what lets the main thread service a GB-master burst.
#define GBA_GB_LINK_CYCLES 512
#define GBA_GB_SLAVE_POLL_CYCLES 256
// The first GBA-slave completion is delayed past the 2-scanline settle window
// used by EonEmerald's live role negotiation (3 * 1232 cycles per scanline).
// That keeps the negotiation listener from mistaking a real GB master probe
// for the legacy bridge's ~512-cycle auto-completion; subsequent bytes use the
// fast poll interval.  The extra ~0.2 ms is a one-time discovery cost.
#define GBA_GB_SLAVE_FIRST_POLL_CYCLES (3 * 1232)

static void _gbaGBLinkEvent(struct mTiming* timing, void* context, uint32_t cyclesLate);
static void _gbaGBLinkReset(struct GBASIODriver* driver);
static void _gbaGBLinkDeinit(struct GBASIODriver* driver);
static void _gbaGBLinkSetMode(struct GBASIODriver* driver, enum GBASIOMode mode);
static bool _gbaGBLinkHandlesMode(struct GBASIODriver* driver, enum GBASIOMode mode);
static int _gbaGBLinkConnectedDevices(struct GBASIODriver* driver);
static int _gbaGBLinkDeviceId(struct GBASIODriver* driver);
static bool _gbaGBLinkStart(struct GBASIODriver* driver);
static uint16_t _gbaGBLinkWriteSIOCNT(struct GBASIODriver* driver, uint16_t value);

void GBASIOGBLinkDriverCreate(struct GBASIOGBLinkDriver* driver, struct GBLinkBridge* bridge) {
	memset(driver, 0, sizeof(*driver));
	driver->d.deinit = _gbaGBLinkDeinit;
	driver->d.reset = _gbaGBLinkReset;
	driver->d.setMode = _gbaGBLinkSetMode;
	driver->d.handlesMode = _gbaGBLinkHandlesMode;
	driver->d.connectedDevices = _gbaGBLinkConnectedDevices;
	driver->d.deviceId = _gbaGBLinkDeviceId;
	driver->d.start = _gbaGBLinkStart;
	driver->d.writeSIOCNT = _gbaGBLinkWriteSIOCNT;
	driver->bridge = bridge;
	driver->event.context = driver;
	driver->event.name = "GBA GB Link";
	driver->event.callback = _gbaGBLinkEvent;
	driver->event.priority = 0x80;
}

static void _gbaGBLinkDeschedule(struct GBASIOGBLinkDriver* driver) {
	if (driver->d.p && driver->d.p->p) {
		mTimingDeschedule(&driver->d.p->p->timing, &driver->event);
	}
}

static void _gbaGBLinkReset(struct GBASIODriver* d) {
	struct GBASIOGBLinkDriver* driver = (struct GBASIOGBLinkDriver*) d;
	_gbaGBLinkDeschedule(driver);
	driver->started = false;
	driver->startPending = false;
	driver->slaveMode = false;
	GBLinkBridgeReset(driver->bridge);
}

static void _gbaGBLinkDeinit(struct GBASIODriver* d) {
	struct GBASIOGBLinkDriver* driver = (struct GBASIOGBLinkDriver*) d;
	// If the GBA still had an external-clock slave transfer armed, the GB
	// side is being detached/closed.  Complete it with the disconnect marker
	// so the game can report the lost peer even while the GB master is idle
	// (and therefore not clocking).  The GBA IRQ stays pending while the core
	// is interrupted and runs as soon as it resumes.
	if (driver->slaveMode && driver->started && d->p && d->p->p) {
		driver->slaveMode = false;
		driver->started = false;
		mLOG(GBA_SIO, DEBUG, "GBLink GB detached, completing GBA slave with 0xFF");
		GBASIONormal8FinishTransfer(d->p, 0xFF, 0);
	}
	_gbaGBLinkDeschedule(driver);
	driver->started = false;
	driver->startPending = false;
	driver->slaveMode = false;
	GBLinkBridgeReset(driver->bridge);
}

static void _gbaGBLinkSetMode(struct GBASIODriver* d, enum GBASIOMode mode) {
	struct GBASIOGBLinkDriver* driver = (struct GBASIOGBLinkDriver*) d;
	if (mode == GBA_SIO_NORMAL_8) {
		return;
	}
	_gbaGBLinkDeschedule(driver);
	driver->started = false;
	driver->startPending = false;
	driver->slaveMode = false;
	if (driver->bridge) {
		GBLinkBridgeCancelGbaSlave(driver->bridge);
	}
}

static bool _gbaGBLinkHandlesMode(struct GBASIODriver* d, enum GBASIOMode mode) {
	UNUSED(d);
	return mode == GBA_SIO_NORMAL_8;
}

static int _gbaGBLinkConnectedDevices(struct GBASIODriver* d) {
	UNUSED(d);
	return 1;
}

static int _gbaGBLinkDeviceId(struct GBASIODriver* d) {
	UNUSED(d);
	return 0;
}

static bool _gbaGBLinkStart(struct GBASIODriver* d) {
	struct GBASIOGBLinkDriver* driver = (struct GBASIOGBLinkDriver*) d;
	// The transfer is configured by the writeSIOCNT callback that follows this
	// call in GBASIOWriteSIOCNT(); there we have the full new SIOCNT value to
	// distinguish the internal-clock master from the external-clock slave.
	driver->startPending = true;
	// Completion is handled by the driver.
	return false;
}

// Normal-mode SIOCNT bit 0 selects the internal clock (master) when set; the
// external clock (slave) has it cleared.
static inline bool _gbaGBLinkInternalClock(uint16_t value) {
	return (value & 0x0001) != 0;
}

// SI (bit 2) reflects whether the GB currently holds a byte for us.  The game
// reads it before starting a transfer, like Gen3-to-GenX's slave-ready check.
static uint16_t _gbaGBLinkWriteSIOCNT(struct GBASIODriver* d, uint16_t value) {
	struct GBASIOGBLinkDriver* driver = (struct GBASIOGBLinkDriver*) d;
	struct GBA* gba = d->p->p;
	const bool internalClock = _gbaGBLinkInternalClock(value);
	const bool start = GBASIONormalIsStart(value) != 0;

	if (GBLinkBridgeHasGbSb(driver->bridge)) {
		value &= ~0x0004;
	} else {
		value |= 0x0004;
	}

	if (driver->startPending) {
		driver->startPending = false;
		// Rising START: configure the transfer according to the new clock bit.
		uint8_t tx = gba->memory.io[GBA_REG(SIODATA8)];
		_gbaGBLinkDeschedule(driver);
		if (internalClock) {
			// GBA master path: preserve the original auto-completing transfer.
			driver->slaveMode = false;
			driver->started = true;
			GBLinkBridgeCancelGbaSlave(driver->bridge);
			// The byte on SO is valid as soon as the transfer is armed.  A GB
			// master probe (Crystal's WaitForLinkedFriend) reads this latch
			// without needing the GBA to clock a full transfer first.
			GBLinkBridgeSetGbaLatch(driver->bridge, tx);
			if (!mTimingIsScheduled(&gba->timing, &driver->event)) {
				mTimingSchedule(&gba->timing, &driver->event, GBA_GB_LINK_CYCLES);
			}
		} else {
			// GBA slave path: arm the external-clock transfer in the bridge
			// and wait for a GB master clock instead of auto-completing.
			driver->slaveMode = true;
			driver->started = true;
			GBLinkBridgeArmGbaSlave(driver->bridge, tx);
			if (!mTimingIsScheduled(&gba->timing, &driver->event)) {
				uint32_t delay = GBA_GB_SLAVE_POLL_CYCLES;
				if (GBLinkBridgeGbaSlaveCount(driver->bridge) == 0) {
					delay = GBA_GB_SLAVE_FIRST_POLL_CYCLES;
				}
				mTimingSchedule(&gba->timing, &driver->event, delay);
			}
			static unsigned slaveArmLog;
			if ((++slaveArmLog & 0x3FF) == 0) {
				mLOG(GBA_SIO, DEBUG, "GBLink GBA slave arm tx=%02X count=%u", tx,
				     GBLinkBridgeGbaSlaveCount(driver->bridge));
			}
			static unsigned slaveArmFirst;
			if (slaveArmFirst < 8) {
				++slaveArmFirst;
				mLOG(GBA_SIO, DEBUG, "GBLink GBA slave arm tx=%02X", tx);
			}
		}
		return value;
	}

	if (internalClock || !start) {
		// Leaving the slave path: internal-clock configuration, START cleared
		// by the game (timeout/role switch/exit), or a mode reset.
		if (driver->slaveMode) {
			_gbaGBLinkDeschedule(driver);
			driver->slaveMode = false;
			driver->started = false;
		}
		GBLinkBridgeCancelGbaSlave(driver->bridge);
	}

	return value;
}

static void _gbaGBLinkEvent(struct mTiming* timing, void* context, uint32_t cyclesLate) {
	UNUSED(timing);
	struct GBASIOGBLinkDriver* driver = context;
	struct GBASIO* sio = driver->d.p;
	if (!sio || !driver->started) {
		return;
	}

	if (driver->slaveMode) {
		struct GBA* gba = sio->p;
		uint8_t rx;
		if (GBLinkBridgeTakeGbaSlaveCompletion(driver->bridge, &rx)) {
			// The GB master clocked the cable.  Clear START, publish the
			// received byte and raise IRQ_SIO if enabled, exactly like the
			// hardware external-clock completion.  The bridge keeps
			// gbaSlaveConfigured set until software re-arms or leaves slave
			// mode, so the GB master waits for the next arm.
			driver->slaveMode = false;
			driver->started = false;
			static unsigned slaveDoneLog;
			if ((++slaveDoneLog & 0x3FF) == 0) {
				mLOG(GBA_SIO, DEBUG, "GBLink GBA slave done rx=%02X count=%u",
				     rx, GBLinkBridgeGbaSlaveCount(driver->bridge));
			}
			GBASIONormal8FinishTransfer(sio, rx, cyclesLate);
			return;
		}

		if (!GBASIONormalIsStart(sio->siocnt)) {
			// The game gave up on the transfer (timeout/exit): leave the slave
			// armed state clear so a GB master clock does not match it.
			driver->slaveMode = false;
			driver->started = false;
			GBLinkBridgeCancelGbaSlave(driver->bridge);
			return;
		}

		if (!GBLinkBridgeGbaSlaveConfigured(driver->bridge)) {
			// The bridge was reset by the GB side (GB reset/deinit) while our
			// external-clock transfer was armed.  Complete it with the
			// disconnect marker so the game notices even if the GB master was
			// idle and not clocking.
			driver->slaveMode = false;
			driver->started = false;
			mLOG(GBA_SIO, DEBUG, "GBLink GB bridge reset, completing GBA slave with 0xFF");
			GBASIONormal8FinishTransfer(sio, 0xFF, cyclesLate);
			return;
		}

		// Software may update SIODATA8 while waiting (trade-menu phases).  Keep
		// the bridge latch in sync with the preloaded byte.
		GBLinkBridgeRefreshGbaSlaveTx(driver->bridge,
			gba->memory.io[GBA_REG(SIODATA8)]);
		if (!mTimingIsScheduled(&gba->timing, &driver->event)) {
			mTimingSchedule(&gba->timing, &driver->event, GBA_GB_SLAVE_POLL_CYCLES);
		}
		return;
	}

	// GBA master path: unchanged auto-completing transfer.
	// The game gave up on this transfer (its timeout expired): stop polling.
	if (!GBASIONormalIsStart(sio->siocnt)) {
		driver->started = false;
		return;
	}

	// Always finish the transfer, like the real cable: the master does not
	// stall waiting for the slave to arm.  If the GB has a byte armed it is
	// consumed; otherwise the transfer reads SERIAL_NO_DATA_BYTE (0xFE), the
	// protocol's "nothing to send" value, instead of repeating stale data.
	uint8_t out = sio->p->memory.io[GBA_REG(SIODATA8)];
	uint8_t in = 0xFF;
	bool armed = GBLinkBridgeHasGbSb(driver->bridge);
	uint8_t gbSb = GBLinkBridgeGbSb(driver->bridge);
	GBLinkBridgeGbaExchange(driver->bridge, out, &in);

	// A byte sitting in SB while the armed flag is clear means the GB wrote a
	// value but did not arm it (or its arm was cleared by a stale timeout).
	// Log it sparsely: it is the signature of the GBA running ahead.
	static unsigned missLog;
	if (!armed && gbSb != 0xFF && gbSb != 0xFE && (++missLog & 0x3FF) == 0) {
		mLOG(GBA_SIO, DEBUG, "GBLink GBA miss gbSb=%02X out=%02X gba=%u gb=%u",
		     gbSb, out, GBLinkBridgeGbaCount(driver->bridge), GBLinkBridgeGbCount(driver->bridge));
	}

	static unsigned logCount;
	if ((++logCount & 0x3FF) == 0) {
		mLOG(GBA_SIO, DEBUG, "GBLink GBA gba=%u gb=%u out=%02X in=%02X",
		     GBLinkBridgeGbaCount(driver->bridge), GBLinkBridgeGbCount(driver->bridge), out, in);
	}

	driver->started = false;
	GBASIONormal8FinishTransfer(sio, in, 0);
}
