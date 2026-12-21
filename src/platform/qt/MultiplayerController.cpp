/* Copyright (c) 2013-2015 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "MultiplayerController.h"
#include "moc_MultiplayerController.cpp"

#include "CoreController.h"
#include "LogController.h"
#include "utils.h"

#ifdef M_CORE_GBA
#include <mgba/internal/gba/gba.h>
#endif
#ifdef M_CORE_GB
#include <mgba/internal/gb/gb.h>
#endif

#include <algorithm>

using namespace QGBA;

MultiplayerController::Player::Player(CoreController* coreController)
	: controller(coreController)
{
}

int MultiplayerController::Player::id() const {
	if (gbaGBLink) {
		return 0;
	}
	if (gbGBLink) {
		return 1;
	}
	switch (controller->platform()) {
#ifdef M_CORE_GBA
	case mPLATFORM_GBA: {
		if (!node.gba) {
			return preferredId;
		}
		int id = node.gba->d.deviceId(&node.gba->d);
		if (id >= 0) {
			return id;
		} else {
			return preferredId;
		}
	}
#endif
#ifdef M_CORE_GB
	case mPLATFORM_GB:
		if (!node.gb) {
			return preferredId;
		}
		return node.gb->id;
#endif
	case mPLATFORM_NONE:
		break;
	}
	return -1;
}

bool MultiplayerController::Player::operator<(const MultiplayerController::Player& other) const {
	return id() < other.id();
}

MultiplayerController::MultiplayerController() {
	GBLinkBridgeInit(&m_gbBridge);
	MutexInit(&m_bridgeFrameMutex);
	ConditionInit(&m_bridgeFrameCond);
	mLockstepInit(&m_lockstep);
	m_lockstep.context = this;
	m_lockstep.lock = [](mLockstep* lockstep) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		controller->m_lock.lock();
	};
	m_lockstep.unlock = [](mLockstep* lockstep) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		controller->m_lock.unlock();
	};
	m_lockstep.signal = [](mLockstep* lockstep, unsigned mask) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		Player* player = controller->lockstepPlayer(0);
		bool woke = false;
		player->waitMask &= ~mask;
		if (!player->waitMask && player->awake < 1) {
			mCoreThreadStopWaiting(player->controller->thread());
			player->awake = 1;
			woke = true;
		}
		return woke;
	};
	m_lockstep.wait = [](mLockstep* lockstep, unsigned mask) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		Player* player = controller->lockstepPlayer(0);
		bool slept = false;
		player->waitMask |= mask;
		if (player->awake > 0) {
			mCoreThreadWaitFromThread(player->controller->thread());
			player->awake = 0;
			slept = true;
		}
		player->controller->setSync(true);
		return slept;
	};
	m_lockstep.addCycles = [](mLockstep* lockstep, int id, int32_t cycles) {
		if (cycles < 0) {
			abort();
		}
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		Player* player = controller->lockstepPlayer(id);
		switch (player->controller->platform()) {
#ifdef M_CORE_GBA
		case mPLATFORM_GBA:
			abort();
			break;
#endif
#ifdef M_CORE_GB
		case mPLATFORM_GB:
			if (!id) {
				player = controller->lockstepPlayer(1);
				player->controller->setSync(false);
				player->cyclesPosted += cycles;
				if (player->awake < 1) {
					player->node.gb->nextEvent += player->cyclesPosted;
				}
				mCoreThreadStopWaiting(player->controller->thread());
				player->awake = 1;
			} else {
				player->controller->setSync(true);
				player->cyclesPosted += cycles;
			}
			break;
#endif
		default:
			break;
		}
	};
	m_lockstep.useCycles = [](mLockstep* lockstep, int id, int32_t cycles) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		Player* player = controller->lockstepPlayer(id);
		player->cyclesPosted -= cycles;
		if (player->cyclesPosted <= 0) {
			mCoreThreadWaitFromThread(player->controller->thread());
			player->awake = 0;
		}
		cycles = player->cyclesPosted;
		return cycles;
	};
	m_lockstep.unusedCycles = [](mLockstep* lockstep, int id) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		Player* player = controller->lockstepPlayer(id);
		auto cycles = player->cyclesPosted;
		return cycles;
	};
	m_lockstep.unload = [](mLockstep* lockstep, int id) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		if (id) {
			Player* player = controller->lockstepPlayer(id);
			player->controller->setSync(true);
			player->cyclesPosted = 0;

			// release master GBA if it is waiting for this GBA
			player = controller->lockstepPlayer(0);
			player->waitMask &= ~(1 << id);
			if (!player->waitMask && player->awake < 1) {
				mCoreThreadStopWaiting(player->controller->thread());
				player->awake = 1;
			}
		} else {
			for (int i = 1; i < controller->m_players.count(); ++i) {
				Player* player = controller->lockstepPlayer(i);
				if (!player) {
					player = controller->player(i);
				}
				if (!player) {
					continue;
				}
				player->controller->setSync(true);
				switch (player->controller->platform()) {
#ifdef M_CORE_GBA
				case mPLATFORM_GBA:
					break;
#endif
#ifdef M_CORE_GB
				case mPLATFORM_GB:
					player->cyclesPosted += reinterpret_cast<GBSIOLockstep*>(lockstep)->players[0]->eventDiff;
					break;
#endif
				default:
					break;
				}
				if (player->awake < 1) {
					switch (player->controller->platform()) {
#ifdef M_CORE_GBA
					case mPLATFORM_GBA:
						break;
#endif
#ifdef M_CORE_GB
					case mPLATFORM_GB:
						player->node.gb->nextEvent += player->cyclesPosted;
						break;
#endif
					default:
						break;
					}
					mCoreThreadStopWaiting(player->controller->thread());
					player->awake = 1;
				}
			}
		}
	};
}

MultiplayerController::~MultiplayerController() {
	GBLinkBridgeDeinit(&m_gbBridge);
	ConditionDeinit(&m_bridgeFrameCond);
	MutexDeinit(&m_bridgeFrameMutex);
	mLockstepDeinit(&m_lockstep);
#ifdef M_CORE_GBA
	if (m_gbaCoordinatorInited) {
		GBASIOLockstepCoordinatorDeinit(&m_gbaCoordinator);
		m_gbaCoordinatorInited = false;
	}
#endif
}

bool MultiplayerController::attachGame(CoreController* controller) {
	QList<CoreController::Interrupter> interrupters;
	interrupters.append(controller);
	for (Player& p : m_pids.values()) {
		interrupters.append(p.controller);
	}

	mCoreThread* thread = controller->thread();
	if (!thread) {
		return false;
	}

	mPlatform platform = controller->platform();
	int gbaCount = countPlatform(mPLATFORM_GBA);
	int gbCount = countPlatform(mPLATFORM_GB);
	switch (platform) {
#ifdef M_CORE_GBA
	case mPLATFORM_GBA:
		if (gbaCount >= MAX_GBAS) {
			return false;
		}
		break;
#endif
#ifdef M_CORE_GB
	case mPLATFORM_GB:
		if (gbCount >= 2) {
			return false;
		}
		break;
#endif
	default:
		return false;
	}

	Player player{controller};
	for (int i = 0; i < MAX_GBAS; ++i) {
		if (m_claimedIds & (1 << i)) {
			continue;
		}
		player.preferredId = i;
		m_claimedIds |= 1 << i;
		break;
	}

	QPair<QString, QString> path(controller->path(), controller->baseDirectory());
	int claimed = m_claimedSaves[path];

	int saveId = 0;
	mCoreConfigGetIntValue(&controller->thread()->core->config, "savePlayerId", &saveId);

	if (claimed) {
		player.saveId = 0;
		for (int i = 0; i < MAX_GBAS; ++i) {
			if (claimed & (1 << i)) {
				continue;
			}
			player.saveId = i + 1;
			break;
		}
		if (!player.saveId) {
			LOG(QT, ERROR) << tr("Couldn't find available save ID");
			player.saveId = 1;
		}
	} else if (saveId) {
		player.saveId = saveId;
	} else {
		player.saveId = 1;
	}
	m_claimedSaves[path] |= 1 << (player.saveId - 1);

	if (platform == mPLATFORM_GBA) {
		++gbaCount;
	} else if (platform == mPLATFORM_GB) {
		++gbCount;
	}
	LinkMode previousMode = m_linkMode;
	LinkMode newMode = computeLinkModeCounts(gbaCount, gbCount);
	bool modeChanged = newMode != previousMode;

	// When the link topology changes (for example a second GB joins a
	// GBA<->GB bridge session so the two GBs must link to each other via
	// lockstep), rebuild every driver from scratch with the lockstep
	// callbacks still in their original order.  Otherwise attach only the new
	// player, exactly like upstream.
	if (modeChanged) {
		teardownAllLinkDrivers();
	}

	int newPid = m_nextPid;
	m_pids.insert(newPid, player);
	++m_nextPid;

	if (modeChanged) {
		m_linkMode = newMode;
		refreshPlayerOrder();
		setupLinkDrivers();
		fixOrder();
		emit gameAttached();
		return true;
	}

	refreshPlayerOrder();
	Player& added = m_pids.find(newPid).value();
	switch (m_linkMode) {
	case LINK_GB_LOCKSTEP:
#ifdef M_CORE_GB
		if (platform == mPLATFORM_GB) {
			struct mCore* core = added.controller->thread()->core;
			GB* gb = static_cast<GB*>(core->board);
			GBSIOLockstepNode* node = new GBSIOLockstepNode;
			GBSIOLockstepNodeCreate(node);
			added.node.gb = node;
			GBSIOLockstepAttachNode(&m_gbLockstep, node);
			GBSIOSetDriver(&gb->sio, &node->d);
			added.attached = true;
		}
#endif
		break;
	case LINK_GBA_LOCKSTEP:
#ifdef M_CORE_GBA
		if (platform == mPLATFORM_GBA) {
			GBASIOLockstepDriver* node = new GBASIOLockstepDriver;
			LockstepUser* user = new LockstepUser;
			mLockstepThreadUserInit(user, added.controller->thread());
			user->controller = this;
			user->pid = newPid;
			user->d.requestedId = [](mLockstepUser* ctx) {
				mLockstepThreadUser* tctx = reinterpret_cast<mLockstepThreadUser*>(ctx);
				LockstepUser* user = static_cast<LockstepUser*>(tctx);
				MultiplayerController* controller = user->controller;
				const auto iter = controller->m_pids.find(user->pid);
				if (iter == controller->m_pids.end()) {
					return -1;
				}
				const Player& p = iter.value();
				return p.preferredId;
			};
			GBASIOLockstepDriverCreate(node, &user->d);
			added.node.gba = node;
			added.attached = false;
			for (auto pid : m_players) {
				Player& other = m_pids.find(pid).value();
				if (other.controller->platform() != mPLATFORM_GBA || !other.node.gba || other.attached) {
					continue;
				}
				struct mCore* otherCore = other.controller->thread()->core;
				GBASIOLockstepCoordinatorAttach(&m_gbaCoordinator, other.node.gba);
				otherCore->setPeripheral(otherCore, mPERIPH_GBA_LINK_PORT, &other.node.gba->d);
				other.attached = true;
			}
		}
#endif
		break;
	default:
		break;
	}
	fixOrder();
	emit gameAttached();
	return true;
}

// Keeps the two independently-threaded cores at the same emulated frame so
// neither runs ahead and sleeps in an audio buffer burst while the other
// needs its serial interrupt serviced.  The GBA<->GB bridge then sees the GB
// run concurrently with the GBA's serial burst instead of once per audio
// buffer, which is what made every byte take several frames.
void MultiplayerController::frameSync(CoreController* controller) {
	MutexLock(&m_bridgeFrameMutex);
	if (!m_gbBridgeActive || !m_bridgeFrameSync) {
		MutexUnlock(&m_bridgeFrameMutex);
		return;
	}
	int role;
	switch (controller->platform()) {
#ifdef M_CORE_GBA
	case mPLATFORM_GBA:
		role = 0;
		break;
#endif
#ifdef M_CORE_GB
	case mPLATFORM_GB:
		role = 1;
		break;
#endif
	default:
		MutexUnlock(&m_bridgeFrameMutex);
		return;
	}
	uint64_t target = ++m_bridgeFrameCount[role];
	ConditionWake(&m_bridgeFrameCond);
	CoreController* other = m_bridgeFrameController[1 - role];
	if (other && other != controller) {
		int waited = 0;
		while (m_bridgeFrameSync && m_bridgeFrameCount[1 - role] < target) {
			if (other->isPaused() || waited >= 200) {
				break;
			}
			ConditionWaitTimed(&m_bridgeFrameCond, &m_bridgeFrameMutex, 5);
			waited += 5;
		}
	}
	MutexUnlock(&m_bridgeFrameMutex);
}

void MultiplayerController::refreshPlayerOrder() {
	m_players = m_pids.keys();
	std::sort(m_players.begin(), m_players.end());
}

int MultiplayerController::countPlatform(mPlatform platform) const {
	int count = 0;
	for (auto it = m_pids.constBegin(); it != m_pids.constEnd(); ++it) {
		if (it.value().controller->platform() == platform) {
			++count;
		}
	}
	return count;
}

MultiplayerController::LinkMode MultiplayerController::computeLinkModeCounts(int gba, int gb) const {
	// Exactly one GBA and one GB: use the GBA-master cable bridge (Time
	// Capsule).  Otherwise keep the stock lockstep topologies: two GBs link
	// with each other through GB lockstep, and GBA-only sessions use GBA
	// lockstep.  Any extra controller of the other kind simply stays
	// unlinked instead of breaking the link between the compatible pair.
	if (gba == 1 && gb == 1) {
		return LINK_BRIDGE;
	}
	if (gb >= 2) {
		return LINK_GB_LOCKSTEP;
	}
	if (gba >= 2) {
		return LINK_GBA_LOCKSTEP;
	}
	if (gb == 1) {
		return LINK_GB_LOCKSTEP;
	}
	if (gba == 1) {
		return LINK_GBA_LOCKSTEP;
	}
	return LINK_NONE;
}

void MultiplayerController::clearBridgeFrameSync() {
	MutexLock(&m_bridgeFrameMutex);
	m_bridgeFrameSync = false;
	m_bridgeFrameController[0] = nullptr;
	m_bridgeFrameController[1] = nullptr;
	ConditionWake(&m_bridgeFrameCond);
	MutexUnlock(&m_bridgeFrameMutex);
}

void MultiplayerController::teardownPlayerDriver(Player& p) {
	if (!p.controller->thread()) {
		return;
	}
	struct mCore* core = p.controller->thread()->core;
	if (!core) {
		return;
	}
	switch (p.controller->platform()) {
#ifdef M_CORE_GBA
	case mPLATFORM_GBA: {
		if (p.gbaGBLink) {
			core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, NULL);
			delete p.gbaGBLink;
			p.gbaGBLink = nullptr;
		} else if (p.node.gba) {
			GBASIOLockstepDriver* node = p.node.gba;
			GBA* gba = static_cast<GBA*>(core->board);
			if (gba->sio.driver == &node->d) {
				core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, NULL);
			}
			if (p.attached) {
				GBASIOLockstepCoordinatorDetach(&m_gbaCoordinator, node);
			}
			delete reinterpret_cast<LockstepUser*>(node->user);
			delete node;
			p.node.gba = nullptr;
		}
		p.attached = false;
		break;
	}
#endif
#ifdef M_CORE_GB
	case mPLATFORM_GB: {
		GB* gb = static_cast<GB*>(core->board);
		if (p.gbGBLink) {
			if (gb->sio.driver == &p.gbGBLink->d) {
				GBSIOSetDriver(&gb->sio, nullptr);
			}
			delete p.gbGBLink;
			p.gbGBLink = nullptr;
		} else if (p.node.gb) {
			GBSIOLockstepNode* node = p.node.gb;
			if (gb->sio.driver == &node->d) {
				GBSIOSetDriver(&gb->sio, nullptr);
			}
			GBSIOLockstepDetachNode(&m_gbLockstep, node);
			delete node;
			p.node.gb = nullptr;
		}
		p.attached = false;
		break;
	}
#endif
	default:
		break;
	}
	p.awake = 1;
	p.cyclesPosted = 0;
	p.waitMask = 0;
}

void MultiplayerController::teardownAllLinkDrivers() {
	// Unblock any frameSync waiters before removing the bridge drivers.
	clearBridgeFrameSync();
	m_gbBridgeActive = false;
	for (auto pid : m_players) {
		auto iter = m_pids.find(pid);
		if (iter == m_pids.end()) {
			continue;
		}
		teardownPlayerDriver(iter.value());
	}
	GBLinkBridgeReset(&m_gbBridge);
#ifdef M_CORE_GB
	// Drop any leftover lockstep state and detach the nodes (teardownPlayerDriver
	// already deleted them).  The lockstep callbacks stay installed.
	GBSIOLockstepInit(&m_gbLockstep);
	m_gbLockstep.d.attached = 0;
	m_gbLockstep.d.transferActive = TRANSFER_IDLE;
	m_gbLockstep.d.transferCycles = 0;
#ifndef NDEBUG
	m_gbLockstep.d.transferId = 0;
#endif
#endif
}

void MultiplayerController::setupLinkDrivers() {
	clearBridgeFrameSync();
	m_gbBridgeActive = false;
#ifdef M_CORE_GBA
	if (m_linkMode != LINK_GBA_LOCKSTEP && m_gbaCoordinatorInited) {
		GBASIOLockstepCoordinatorDeinit(&m_gbaCoordinator);
		m_gbaCoordinatorInited = false;
	}
#endif
	switch (m_linkMode) {
	case LINK_NONE:
		break;
	case LINK_BRIDGE: {
		// A new session starts with a clean cable: the counters and the pending
		// byte of the other side are dropped.
		GBLinkBridgeReset(&m_gbBridge);
		CoreController* gbaController = nullptr;
		CoreController* gbController = nullptr;
		for (auto pid : m_players) {
			auto iter = m_pids.find(pid);
			if (iter == m_pids.end()) {
				continue;
			}
			Player& p = iter.value();
			struct mCore* core = p.controller->thread() ? p.controller->thread()->core : nullptr;
			if (!core) {
				continue;
			}
			switch (p.controller->platform()) {
#ifdef M_CORE_GBA
			case mPLATFORM_GBA:
				gbaController = p.controller;
				if (!p.gbaGBLink) {
					p.gbaGBLink = new GBASIOGBLinkDriver;
					GBASIOGBLinkDriverCreate(p.gbaGBLink, &m_gbBridge);
				}
				core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, &p.gbaGBLink->d);
				p.attached = true;
				break;
#endif
#ifdef M_CORE_GB
			case mPLATFORM_GB: {
				gbController = p.controller;
				GB* gb = static_cast<GB*>(core->board);
				if (!p.gbGBLink) {
					p.gbGBLink = new GBSIOGBLinkDriver;
					GBSIOGBLinkDriverCreate(p.gbGBLink, &m_gbBridge);
				}
				GBSIOSetDriver(&gb->sio, &p.gbGBLink->d);
				p.attached = true;
				break;
			}
#endif
			default:
				break;
			}
		}
		m_gbBridgeActive = true;
		MutexLock(&m_bridgeFrameMutex);
		m_bridgeFrameController[0] = gbaController;
		m_bridgeFrameController[1] = gbController;
		m_bridgeFrameCount[0] = 0;
		m_bridgeFrameCount[1] = 0;
		m_bridgeFrameSync = gbaController && gbController;
		ConditionWake(&m_bridgeFrameCond);
		MutexUnlock(&m_bridgeFrameMutex);
		break;
	}
	case LINK_GB_LOCKSTEP: {
#ifdef M_CORE_GB
		for (auto pid : m_players) {
			auto iter = m_pids.find(pid);
			if (iter == m_pids.end()) {
				continue;
			}
			Player& p = iter.value();
			if (p.controller->platform() != mPLATFORM_GB || !p.controller->thread()) {
				continue;
			}
			struct mCore* core = p.controller->thread()->core;
			if (!core) {
				continue;
			}
			GB* gb = static_cast<GB*>(core->board);
			GBSIOLockstepNode* node = new GBSIOLockstepNode;
			GBSIOLockstepNodeCreate(node);
			p.node.gb = node;
			GBSIOLockstepAttachNode(&m_gbLockstep, node);
			GBSIOSetDriver(&gb->sio, &node->d);
			p.attached = true;
		}
#endif
		break;
	}
	case LINK_GBA_LOCKSTEP: {
#ifdef M_CORE_GBA
		if (m_gbaCoordinatorInited) {
			GBASIOLockstepCoordinatorDeinit(&m_gbaCoordinator);
		}
		GBASIOLockstepCoordinatorInit(&m_gbaCoordinator);
		m_gbaCoordinatorInited = true;
		int gbaCount = 0;
		for (auto pid : m_players) {
			auto iter = m_pids.find(pid);
			if (iter == m_pids.end()) {
				continue;
			}
			Player& p = iter.value();
			if (p.controller->platform() != mPLATFORM_GBA || !p.controller->thread()) {
				continue;
			}
			struct mCore* core = p.controller->thread()->core;
			if (!core) {
				continue;
			}
			++gbaCount;
			GBASIOLockstepDriver* node = new GBASIOLockstepDriver;
			LockstepUser* user = new LockstepUser;
			mLockstepThreadUserInit(user, p.controller->thread());
			user->controller = this;
			user->pid = pid;
			user->d.requestedId = [](mLockstepUser* ctx) {
				mLockstepThreadUser* tctx = reinterpret_cast<mLockstepThreadUser*>(ctx);
				LockstepUser* user = static_cast<LockstepUser*>(tctx);
				MultiplayerController* controller = user->controller;
				const auto iter = controller->m_pids.find(user->pid);
				if (iter == controller->m_pids.end()) {
					return -1;
				}
				const Player& p = iter.value();
				return p.preferredId;
			};
			GBASIOLockstepDriverCreate(node, &user->d);
			p.node.gba = node;
			p.attached = false;
		}
		if (gbaCount >= 2) {
			for (auto pid : m_players) {
				auto iter = m_pids.find(pid);
				if (iter == m_pids.end()) {
					continue;
				}
				Player& p = iter.value();
				if (p.controller->platform() != mPLATFORM_GBA || !p.node.gba || p.attached || !p.controller->thread()) {
					continue;
				}
				struct mCore* core = p.controller->thread()->core;
				if (!core) {
					continue;
				}
				GBASIOLockstepCoordinatorAttach(&m_gbaCoordinator, p.node.gba);
				core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, &p.node.gba->d);
				p.attached = true;
			}
		}
#endif
		break;
	}
	}
}

void MultiplayerController::detachGame(CoreController* controller) {
	if (m_players.empty()) {
		return;
	}
	mCoreThread* thread = controller->thread();
	if (!thread) {
		return;
	}
	QList<CoreController::Interrupter> interrupters;

	int pid = -1;
	for (int i = 0; i < m_players.count(); ++i) {
		Player* p = player(i);
		if (!p) {
			continue;
		}
		CoreController* playerController = p->controller;
		if (playerController == controller) {
			pid = m_players[i];
		}
		interrupters.append(playerController);
	}
	if (pid < 0) {
		LOG(QT, WARN) << tr("Trying to detach a multiplayer player that's not attached");
		return;
	}

	Player& leaving = m_pids.find(pid).value();
	int remainingGba = countPlatform(mPLATFORM_GBA) - (leaving.controller->platform() == mPLATFORM_GBA ? 1 : 0);
	int remainingGb = countPlatform(mPLATFORM_GB) - (leaving.controller->platform() == mPLATFORM_GB ? 1 : 0);
	LinkMode newMode = computeLinkModeCounts(remainingGba, remainingGb);
	bool modeChanged = newMode != m_linkMode;

	if (modeChanged) {
		teardownAllLinkDrivers();
	} else {
		teardownPlayerDriver(leaving);
	}

	// TODO: This might change if we replace the ROM--make sure to handle this properly
	QPair<QString, QString> path(controller->path(), controller->baseDirectory());
	Player& p = m_pids.find(pid).value();
	if (!p.saveId) {
		LOG(QT, WARN) << tr("Clearing invalid save ID");
	} else {
		m_claimedSaves[path] &= ~(1 << (p.saveId - 1));
		if (!m_claimedSaves[path]) {
			m_claimedSaves.remove(path);
		}
	}

	if (p.preferredId < 0) {
		LOG(QT, WARN) << tr("Clearing invalid preferred ID");
	} else {
		m_claimedIds &= ~(1 << p.preferredId);
	}

	m_pids.remove(pid);
	if (m_pids.size() == 0) {
		m_linkMode = LINK_NONE;
#ifdef M_CORE_GBA
		if (m_gbaCoordinatorInited) {
			GBASIOLockstepCoordinatorDeinit(&m_gbaCoordinator);
			m_gbaCoordinatorInited = false;
		}
#endif
	} else if (modeChanged) {
		m_linkMode = newMode;
		refreshPlayerOrder();
		setupLinkDrivers();
		fixOrder();
	} else {
		refreshPlayerOrder();
		fixOrder();
	}
	emit gameDetached();
}

int MultiplayerController::playerId(CoreController* controller) const {
	for (int i = 0; i < m_players.count(); ++i) {
		const Player* p = player(i);
		if (!p) {
			LOG(QT, ERROR) << tr("Trying to get player ID for a multiplayer player that's not attached");
			return -1;
		}
		if (p->controller == controller) {
			return i;
		}
	}
	return -1;
}

int MultiplayerController::saveId(CoreController* controller) const {
	for (int i = 0; i < m_players.count(); ++i) {
		const Player* p = player(i);
		if (!p) {
			LOG(QT, ERROR) << tr("Trying to get save ID for a multiplayer player that's not attached");
			return -1;
		}
		if (p->controller == controller) {
			return p->saveId;
		}
	}
	return -1;
}

int MultiplayerController::attached() {
	switch (m_linkMode) {
	case LINK_BRIDGE: {
		int num = 0;
		for (auto pid : m_players) {
			if (m_pids.find(pid).value().attached) {
				++num;
			}
		}
		return num;
	}
	case LINK_GB_LOCKSTEP:
		return m_lockstep.attached;
	case LINK_GBA_LOCKSTEP:
#ifdef M_CORE_GBA
		return saturateCast<int>(GBASIOLockstepCoordinatorAttached(&m_gbaCoordinator));
#else
		return 0;
#endif
	case LINK_NONE:
	default:
		return 0;
	}
}

MultiplayerController::Player* MultiplayerController::player(int id) {
	if (id >= m_players.size()) {
		return nullptr;
	}
	int pid = m_players[id];
	auto iter = m_pids.find(pid);
	if (iter == m_pids.end()) {
		return nullptr;
	}
	return &iter.value();
}

const MultiplayerController::Player* MultiplayerController::player(int id) const {
	if (id >= m_players.size()) {
		return nullptr;
	}
	int pid = m_players[id];
	auto iter = m_pids.find(pid);
	if (iter == m_pids.end()) {
		return nullptr;
	}
	return &iter.value();
}

MultiplayerController::Player* MultiplayerController::lockstepPlayer(int id) {
#ifdef M_CORE_GB
	if (m_linkMode == LINK_GB_LOCKSTEP) {
		// GB lockstep may swap node ids when player 2 claims the shift
		// clock, so resolve the player through the lockstep's current
		// node slot instead of the order in m_players.
		if (id < 0 || id >= MAX_GBS) {
			return nullptr;
		}
		GBSIOLockstepNode* node = m_gbLockstep.players[id];
		if (node) {
			for (auto it = m_pids.begin(); it != m_pids.end(); ++it) {
				if (it.value().node.gb == node) {
					return &it.value();
				}
			}
		}
		return nullptr;
	}
#endif
	return player(id);
}

void MultiplayerController::fixOrder() {
	refreshPlayerOrder();
	if (m_linkMode == LINK_GB_LOCKSTEP) {
		// The GB lockstep callbacks address players by node id (player(0) is
		// the master, player(1) the slave), so keep the GB players at the
		// front in that order even if an unlinked GBA window is also open.
		QList<int> ordered;
		for (int nodeId = 0; nodeId < 2; ++nodeId) {
			for (int pid : m_players) {
				Player& p = m_pids.find(pid).value();
				if (p.controller->platform() == mPLATFORM_GB && p.node.gb && p.node.gb->id == nodeId) {
					ordered.append(pid);
				}
			}
		}
		for (int pid : m_players) {
			Player& p = m_pids.find(pid).value();
			if (p.controller->platform() == mPLATFORM_GB && p.node.gb && p.node.gb->id < 2) {
				continue;
			}
			ordered.append(pid);
		}
		m_players = ordered;
	}
}
