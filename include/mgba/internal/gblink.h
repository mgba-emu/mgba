/* Copyright (c) 2026 eonlynx
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#ifndef M_GBLINK_H
#define M_GBLINK_H

#include <mgba-util/common.h>

#include <string.h>

CXX_GUARD_START

#include <mgba-util/threading.h>
#include <mgba/core/timing.h>
#include <mgba/gba/interface.h>
#include <mgba/gb/interface.h>

// GBA <-> GB link bridge.
//
// This is a passive cable, not a protocol.  Both clock roles are supported:
//
//   - GBA master / GB slave: the GBA drives normal 8-bit SIO with the internal
//     clock; a GBA transfer clocks the armed GB byte.  The GBA samples the GB
//     byte written to SB and the GB completes once the GBA clocked it.
//   - GB master / GBA slave: the GB drives an internal-clock transfer while
//     the GBA has an external-clock transfer armed (START active).  The GB
//     clocks its byte into the GBA, receives the GBA's preloaded SIODATA8
//     byte, and the GBA completes its transfer (START clear + serial IRQ) via
//     its polling event on the GBA thread.
//
// The cores run in separate threads, so every exchange is guarded by the
// bridge mutex.  A real transfer is only completed when both sides are ready;
// otherwise the historical discovery/probe path stays intact.

struct GBLinkBridge {
	uint8_t gbaLatch;   // last byte clocked out by the GBA
	uint8_t gbaData;    // byte clocked out by the last *armed* GBA-master transfer
	uint8_t gbSb;       // last byte the GB wrote to SB
	bool gbArmed;       // the GB is armed and waiting for the GBA to clock it
	uint32_t gbaCount;  // completed GBA-master transfers
	uint32_t gbCount;   // completed GB-slave transfers
	uint32_t gbTime;    // GB timing clock snapshot, updated by the GB side
	uint32_t lastExchangeGbTime;
	bool exchangeSeen;
	// GB master -> GBA slave state.  gbaSlaveConfigured stays true between the
	// GBA's transfers while it is in external-clock mode, so a GB master clock
	// waits for the next arm instead of falling back to the discovery probe.
	bool gbaSlaveConfigured;
	bool gbaSlaveArmed;
	bool gbaSlavePending;
	uint8_t gbaSlaveTx;
	uint8_t gbaSlaveRx;
	uint32_t gbaSlaveExchanges;
	Mutex mutex;
};

// Minimum GB-emulated cycles between two armed exchanges.  Crystal's serial
// ISR copies hSerialSend into SB and arms the next external-clock transfer
// immediately, but hSerialSend is only refreshed by the GB main loop after
// Serial_ExchangeByte returns: a 48-iteration delay loop plus ISR/main-loop
// overhead is ~1000-1200 cycles.  If the GBA clocks the next byte before that
// refresh, the ISR loads the stale 0xFE left by the previous ISR; the GBA
// ignores that byte and repeats its own outgoing byte, which corrupts the
// GB's received block (dropped/duplicated bytes shift the party data and
// nicknames).  1536 cycles minus the 256-cycle GB poll granularity left only
// ~200-500 cycles of margin and occasionally raced.  3072 cycles (~0.73 ms)
// leaves comfortable headroom while staying below the nominal 12-scanline GBA
// slot (~3696 GB cycles), so normal throughput is unaffected.
#define GBLINK_MIN_GB_CYCLES 3072u

struct GBASIOGBLinkDriver {
	struct GBASIODriver d;
	struct GBLinkBridge* bridge;
	struct mTimingEvent event;
	bool started;
	bool startPending; // Start callback ran, waiting for writeSIOCNT's new value
	bool slaveMode;    // active transfer is GBA external-clock slave
};

struct GBSIOGBLinkDriver {
	struct GBSIODriver d;
	struct GBLinkBridge* bridge;
	struct mTimingEvent event;
	uint8_t sb;
	uint32_t waitForGba;
	uint32_t waited;
	bool waiting;
	bool waitingForGbaSlave; // GB master transfer waiting for GBA slave rearm
};

static inline void GBLinkBridgeInit(struct GBLinkBridge* bridge) {
	memset(bridge, 0, sizeof(*bridge));
	bridge->gbaLatch = 0xFF;
	bridge->gbaData = 0xFF;
	bridge->gbSb = 0xFF;
	bridge->gbaSlaveTx = 0xFF;
	bridge->gbaSlaveRx = 0xFF;
	MutexInit(&bridge->mutex);
}

static inline void GBLinkBridgeDeinit(struct GBLinkBridge* bridge) {
	MutexDeinit(&bridge->mutex);
}

// Drops any half-finished transfer when a link session ends.
static inline void GBLinkBridgeReset(struct GBLinkBridge* bridge) {
	MutexLock(&bridge->mutex);
	bridge->gbaLatch = 0xFF;
	bridge->gbaData = 0xFF;
	bridge->gbSb = 0xFF;
	bridge->gbArmed = false;
	bridge->gbaCount = 0;
	bridge->gbCount = 0;
	bridge->gbTime = 0;
	bridge->lastExchangeGbTime = 0;
	bridge->exchangeSeen = false;
	bridge->gbaSlaveConfigured = false;
	bridge->gbaSlaveArmed = false;
	bridge->gbaSlavePending = false;
	bridge->gbaSlaveTx = 0xFF;
	bridge->gbaSlaveRx = 0xFF;
	bridge->gbaSlaveExchanges = 0;
	MutexUnlock(&bridge->mutex);
}

static inline void GBLinkBridgeSetGbTime(struct GBLinkBridge* bridge, uint32_t time) {
	MutexLock(&bridge->mutex);
	bridge->gbTime = time;
	MutexUnlock(&bridge->mutex);
}

static inline void GBLinkBridgeSetGbSb(struct GBLinkBridge* bridge, uint8_t sb) {
	MutexLock(&bridge->mutex);
	bridge->gbSb = sb;
	MutexUnlock(&bridge->mutex);
}

static inline void GBLinkBridgeArm(struct GBLinkBridge* bridge, bool armed) {
	MutexLock(&bridge->mutex);
	bridge->gbArmed = armed;
	MutexUnlock(&bridge->mutex);
}

// Publishes the GB's byte and arms the transfer atomically, returning the
// number of GBA clocks seen so far.  The GB then waits for gbaCount + 1, so a
// clock cannot slip between "publish the byte" and "start waiting for it".
static inline uint32_t GBLinkBridgeArmWithCount(struct GBLinkBridge* bridge, uint8_t sb) {
	uint32_t count;
	MutexLock(&bridge->mutex);
	bridge->gbSb = sb;
	bridge->gbArmed = true;
	count = bridge->gbaCount;
	MutexUnlock(&bridge->mutex);
	return count;
}

static inline uint32_t GBLinkBridgeGbaCount(struct GBLinkBridge* bridge) {
	uint32_t count;
	MutexLock(&bridge->mutex);
	count = bridge->gbaCount;
	MutexUnlock(&bridge->mutex);
	return count;
}

static inline uint32_t GBLinkBridgeGbCount(struct GBLinkBridge* bridge) {
	uint32_t count;
	MutexLock(&bridge->mutex);
	count = bridge->gbCount;
	MutexUnlock(&bridge->mutex);
	return count;
}

// Publish the byte the GBA currently presents on SO, even before the first
// transfer completes.  A GB that probes the cable as clock master samples this
// latch, so a GBA that has just entered link mode is visible immediately
// instead of only after it happens to catch a GB arming window.
static inline void GBLinkBridgeSetGbaLatch(struct GBLinkBridge* bridge, uint8_t byte) {
	MutexLock(&bridge->mutex);
	bridge->gbaLatch = byte;
	MutexUnlock(&bridge->mutex);
}

static inline uint8_t GBLinkBridgeGbaLatch(struct GBLinkBridge* bridge) {
	uint8_t byte;
	MutexLock(&bridge->mutex);
	byte = bridge->gbaLatch;
	MutexUnlock(&bridge->mutex);
	return byte;
}

static inline bool GBLinkBridgeHasGbSb(struct GBLinkBridge* bridge) {
	bool has;
	MutexLock(&bridge->mutex);
	has = bridge->gbArmed;
	MutexUnlock(&bridge->mutex);
	return has;
}

static inline uint8_t GBLinkBridgeGbSb(struct GBLinkBridge* bridge) {
	uint8_t sb;
	MutexLock(&bridge->mutex);
	sb = bridge->gbSb;
	MutexUnlock(&bridge->mutex);
	return sb;
}

// GBA side: one master transfer finished.  The master never stalls, exactly
// like the real cable; a transfer that finds nothing armed still completes and
// reads SERIAL_NO_DATA_BYTE (0xFE), which the protocol ignores.
//
// Only a transfer that actually clocked an armed GB byte counts as a completed
// GB transfer, which keeps the two streams one byte to one byte.  That
// transfer's outgoing byte is stored in gbaData, because by the time the GB
// notices the clock the GBA may already have sent later (unarmed) bytes, and
// gbaLatch would no longer be the byte for this transfer.
static inline void GBLinkBridgeGbaExchange(struct GBLinkBridge* bridge, uint8_t out, uint8_t* in) {
	MutexLock(&bridge->mutex);
	bridge->gbaLatch = out;
	bool ready = bridge->gbArmed && (!bridge->exchangeSeen
		|| (uint32_t) (bridge->gbTime - bridge->lastExchangeGbTime) >= GBLINK_MIN_GB_CYCLES);
	if (ready) {
		bridge->exchangeSeen = true;
		bridge->lastExchangeGbTime = bridge->gbTime;
		bridge->gbaData = out;
		*in = bridge->gbSb;
		bridge->gbArmed = false;
		++bridge->gbaCount;
	} else {
		*in = 0xFE;
	}
	MutexUnlock(&bridge->mutex);
}

// GB side: complete the armed transfer once the GBA has clocked it.
static inline bool GBLinkBridgeGbFinish(struct GBLinkBridge* bridge, uint32_t waitFor, uint8_t* in) {
	bool ok;
	MutexLock(&bridge->mutex);
	ok = (int32_t) (bridge->gbaCount - waitFor) >= 0;
	if (ok) {
		*in = bridge->gbaData;
		++bridge->gbCount;
	}
	MutexUnlock(&bridge->mutex);
	return ok;
}

// GBA side: arm an external-clock slave transfer with the byte preloaded in
// SIODATA8.  The GB master will consume this latch when it clocks the cable.
static inline void GBLinkBridgeArmGbaSlave(struct GBLinkBridge* bridge, uint8_t tx) {
	MutexLock(&bridge->mutex);
	bridge->gbaSlaveConfigured = true;
	bridge->gbaSlaveArmed = true;
	bridge->gbaSlavePending = false;
	bridge->gbaSlaveTx = tx;
	MutexUnlock(&bridge->mutex);
}

// GBA side: software changed the preloaded byte (trade-menus update SIODATA8
// while the transfer is still waiting for the GB master clock).
static inline void GBLinkBridgeRefreshGbaSlaveTx(struct GBLinkBridge* bridge, uint8_t tx) {
	MutexLock(&bridge->mutex);
	if (bridge->gbaSlaveArmed) {
		bridge->gbaSlaveTx = tx;
	}
	MutexUnlock(&bridge->mutex);
}

// GBA side: leave external-clock slave mode (software cleared START, switched
// to the internal clock, changed SIO mode, reset or detached the driver).
static inline void GBLinkBridgeCancelGbaSlave(struct GBLinkBridge* bridge) {
	MutexLock(&bridge->mutex);
	bridge->gbaSlaveConfigured = false;
	bridge->gbaSlaveArmed = false;
	bridge->gbaSlavePending = false;
	MutexUnlock(&bridge->mutex);
}

static inline bool GBLinkBridgeGbaSlaveConfigured(struct GBLinkBridge* bridge) {
	bool configured;
	MutexLock(&bridge->mutex);
	configured = bridge->gbaSlaveConfigured;
	MutexUnlock(&bridge->mutex);
	return configured;
}

// GB side (GB master transfer): if the GBA has an external-clock slave
// transfer armed, consume it atomically and return both exchanged bytes.  The
// GBA completion is left pending for the GBA thread to finish (START clear +
// serial IRQ).
static inline bool GBLinkBridgeGbMasterExchange(struct GBLinkBridge* bridge, uint8_t gbTx, uint8_t* gbRx) {
	bool ok = false;
	MutexLock(&bridge->mutex);
	if (bridge->gbaSlaveArmed) {
		bridge->gbaSlaveArmed = false;
		bridge->gbaSlavePending = true;
		bridge->gbaSlaveRx = gbTx;
		*gbRx = bridge->gbaSlaveTx;
		bridge->gbaLatch = bridge->gbaSlaveTx;
		++bridge->gbaSlaveExchanges;
		ok = true;
	}
	MutexUnlock(&bridge->mutex);
	return ok;
}

static inline uint32_t GBLinkBridgeGbaSlaveCount(struct GBLinkBridge* bridge) {
	uint32_t count;
	MutexLock(&bridge->mutex);
	count = bridge->gbaSlaveExchanges;
	MutexUnlock(&bridge->mutex);
	return count;
}

// GBA side: pick up the byte the GB master clocked in, if a transfer completed.
static inline bool GBLinkBridgeTakeGbaSlaveCompletion(struct GBLinkBridge* bridge, uint8_t* rx) {
	bool ok = false;
	MutexLock(&bridge->mutex);
	if (bridge->gbaSlavePending) {
		*rx = bridge->gbaSlaveRx;
		bridge->gbaSlavePending = false;
		ok = true;
	}
	MutexUnlock(&bridge->mutex);
	return ok;
}

void GBASIOGBLinkDriverCreate(struct GBASIOGBLinkDriver* driver, struct GBLinkBridge* bridge);
void GBSIOGBLinkDriverCreate(struct GBSIOGBLinkDriver* driver, struct GBLinkBridge* bridge);

CXX_GUARD_END

#endif
