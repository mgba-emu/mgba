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
		Player* player = controller->player(0);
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
		Player* player = controller->player(0);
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
		Player* player = controller->player(id);
		switch (player->controller->platform()) {
#ifdef M_CORE_GBA
		case mPLATFORM_GBA:
			abort();
			break;
#endif
#ifdef M_CORE_GB
		case mPLATFORM_GB:
			if (!id) {
				player = controller->player(1);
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
		Player* player = controller->player(id);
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
		Player* player = controller->player(id);
		auto cycles = player->cyclesPosted;
		return cycles;
	};
	m_lockstep.unload = [](mLockstep* lockstep, int id) {
		MultiplayerController* controller = static_cast<MultiplayerController*>(lockstep->context);
		if (id) {
			Player* player = controller->player(id);
			player->controller->setSync(true);
			player->cyclesPosted = 0;

			// release master GBA if it is waiting for this GBA
			player = controller->player(0);
			player->waitMask &= ~(1 << id);
			if (!player->waitMask && player->awake < 1) {
				mCoreThreadStopWaiting(player->controller->thread());
				player->awake = 1;
			}
		} else {
			for (int i = 1; i < controller->m_players.count(); ++i) {
				Player* player = controller->player(i);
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
	if (m_platform == mPLATFORM_GBA) {
		GBASIOLockstepCoordinatorDeinit(&m_gbaCoordinator);
	}
}

bool MultiplayerController::attachGame(CoreController* controller) {
	QList<CoreController::Interrupter> interrupters;
	interrupters.append(controller);
	for (Player& p : m_pids.values()) {
		interrupters.append(p.controller);
	}

	bool doDelayedAttach = false;
	if (m_platform == mPLATFORM_NONE) {
		switch (controller->platform()) {
#ifdef M_CORE_GBA
		case mPLATFORM_GBA:
			GBASIOLockstepCoordinatorInit(&m_gbaCoordinator);
			break;
#endif
#ifdef M_CORE_GB
		case mPLATFORM_GB:
			GBSIOLockstepInit(&m_gbLockstep);
			break;
#endif
		default:
			return false;
		}
		m_platform = controller->platform();
	} else if (controller->platform() != m_platform) {
		// One GBA and one GB: bridge their SIO instead of using lockstep.
		if (m_gbBridgeActive || m_pids.size() != 1) {
			return false;
		}
		m_gbBridgeActive = true;
	}

	mCoreThread* thread = controller->thread();
	if (!thread) {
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
	switch (controller->platform()) {
#ifdef M_CORE_GBA
	case mPLATFORM_GBA: {
		if (attached() >= MAX_GBAS) {
			return false;
		}

		if (!m_gbBridgeActive) {
			GBASIOLockstepDriver* node = new GBASIOLockstepDriver;
			LockstepUser* user = new LockstepUser;
			mLockstepThreadUserInit(user, thread);
			user->controller = this;
			user->pid = m_nextPid;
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
			player.node.gba = node;

			if (m_pids.size()) {
				doDelayedAttach = true;
			}
		}
		break;
	}
#endif
#ifdef M_CORE_GB
	case mPLATFORM_GB: {
		if (attached() >= 2) {
			return false;
		}

		if (!m_gbBridgeActive) {
			GB* gb = static_cast<GB*>(thread->core->board);

			GBSIOLockstepNode* node = new GBSIOLockstepNode;
			GBSIOLockstepNodeCreate(node);
			GBSIOLockstepAttachNode(&m_gbLockstep, node);
			player.node.gb = node;
			player.attached = true;

			GBSIOSetDriver(&gb->sio, &node->d);
		}
		break;
	}
#endif
	default:
		return false;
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

	m_pids.insert(m_nextPid, player);
	++m_nextPid;
	fixOrder();

	if (m_gbBridgeActive) {
		attachBridgeDrivers();
	} else if (doDelayedAttach) {
		for (auto pid: m_players) {
			Player& player = m_pids.find(pid).value();
			if (player.attached) {
				continue;
			}
			struct mCore* core = player.controller->thread()->core;
			GBASIOLockstepCoordinatorAttach(&m_gbaCoordinator, player.node.gba);
			core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, &player.node.gba->d);
			player.attached = true;
		}
	}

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

void MultiplayerController::attachBridgeDrivers() {
	// A new session starts with a clean cable: the counters and the pending
	// byte of the other side are dropped.
	GBLinkBridgeReset(&m_gbBridge);
	CoreController* controllers[2] = {nullptr, nullptr};
	for (auto pid : m_players) {
		Player& p = m_pids.find(pid).value();
		struct mCore* core = p.controller->thread()->core;
		if (!core) {
			continue;
		}
		switch (p.controller->platform()) {
#ifdef M_CORE_GBA
		case mPLATFORM_GBA: {
			controllers[0] = p.controller;
			if (p.node.gba) {
				if (p.attached) {
					GBA* gba = static_cast<GBA*>(core->board);
					if (gba->sio.driver == &p.node.gba->d) {
						core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, NULL);
					}
					GBASIOLockstepCoordinatorDetach(&m_gbaCoordinator, p.node.gba);
				}
				delete reinterpret_cast<LockstepUser*>(p.node.gba->user);
				delete p.node.gba;
				p.node.gba = nullptr;
			}
			if (!p.gbaGBLink) {
				p.gbaGBLink = new GBASIOGBLinkDriver;
				GBASIOGBLinkDriverCreate(p.gbaGBLink, &m_gbBridge);
			}
			core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, &p.gbaGBLink->d);
			p.attached = true;
			break;
		}
#endif
#ifdef M_CORE_GB
		case mPLATFORM_GB: {
			controllers[1] = p.controller;
			GB* gb = static_cast<GB*>(core->board);
			if (p.node.gb) {
				GBSIOLockstepNode* node = reinterpret_cast<GBSIOLockstepNode*>(gb->sio.driver);
				GBSIOSetDriver(&gb->sio, nullptr);
				if (node) {
					GBSIOLockstepDetachNode(&m_gbLockstep, node);
					delete node;
				}
				p.node.gb = nullptr;
			}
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
	MutexLock(&m_bridgeFrameMutex);
	m_bridgeFrameController[0] = controllers[0];
	m_bridgeFrameController[1] = controllers[1];
	m_bridgeFrameCount[0] = 0;
	m_bridgeFrameCount[1] = 0;
	m_bridgeFrameSync = controllers[0] && controllers[1];
	ConditionWake(&m_bridgeFrameCond);
	MutexUnlock(&m_bridgeFrameMutex);
}

void MultiplayerController::detachBridgeDrivers() {
	MutexLock(&m_bridgeFrameMutex);
	m_bridgeFrameSync = false;
	m_bridgeFrameController[0] = nullptr;
	m_bridgeFrameController[1] = nullptr;
	ConditionWake(&m_bridgeFrameCond);
	MutexUnlock(&m_bridgeFrameMutex);
	for (auto pid : m_players) {
		Player& p = m_pids.find(pid).value();
		struct mCore* core = p.controller->thread()->core;
		if (!core) {
			continue;
		}
		if (p.gbaGBLink) {
			core->setPeripheral(core, mPERIPH_GBA_LINK_PORT, NULL);
			delete p.gbaGBLink;
			p.gbaGBLink = nullptr;
		}
		if (p.gbGBLink) {
			GB* gb = static_cast<GB*>(core->board);
			GBSIOSetDriver(&gb->sio, nullptr);
			delete p.gbGBLink;
			p.gbGBLink = nullptr;
		}
		p.attached = false;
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
	if (m_gbBridgeActive) {
		detachBridgeDrivers();
		m_gbBridgeActive = false;
	} else {
	switch (controller->platform()) {
#ifdef M_CORE_GBA
	case mPLATFORM_GBA: {
		GBA* gba = static_cast<GBA*>(thread->core->board);
		Player& p = m_pids.find(pid).value();
		GBASIODriver* node = gba->sio.driver;
		if (node == &p.node.gba->d) {
			thread->core->setPeripheral(thread->core, mPERIPH_GBA_LINK_PORT, NULL);
		}
		if (p.attached) {
			GBASIOLockstepCoordinatorDetach(&m_gbaCoordinator, p.node.gba);
		}
		delete reinterpret_cast<LockstepUser*>(p.node.gba->user);
		delete p.node.gba;
		break;
	}
#endif
#ifdef M_CORE_GB
	case mPLATFORM_GB: {
		GB* gb = static_cast<GB*>(thread->core->board);
		GBSIOLockstepNode* node = reinterpret_cast<GBSIOLockstepNode*>(gb->sio.driver);
		GBSIOSetDriver(&gb->sio, nullptr);
		if (node) {
			GBSIOLockstepDetachNode(&m_gbLockstep, node);
			delete node;
		}
		break;
	}
#endif
	default:
		break;
	}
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
		if (m_platform == mPLATFORM_GBA) {
			GBASIOLockstepCoordinatorDeinit(&m_gbaCoordinator);
		}
		m_platform = mPLATFORM_NONE;
	} else {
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
	int num = 0;
	if (m_gbBridgeActive) {
		for (auto pid : m_players) {
			if (m_pids.find(pid).value().attached) {
				++num;
			}
		}
		return num;
	}
	switch (m_platform) {
	case mPLATFORM_GB:
		num = m_lockstep.attached;
		break;
	case mPLATFORM_GBA:
		num = saturateCast<int>(GBASIOLockstepCoordinatorAttached(&m_gbaCoordinator));
		break;
	default:
		break;
	}
	return num;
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

void MultiplayerController::fixOrder() {
	m_players.clear();
	m_players = m_pids.keys();
	std::sort(m_players.begin(), m_players.end());
	if (m_gbBridgeActive) {
		return;
	}
	switch (m_platform) {
#ifdef M_CORE_GBA
	case mPLATFORM_GBA:
		// TODO: fix
		/*for (int pid : m_pids.keys()) {
			Player& p = m_pids.find(pid).value();
			GBA* gba = static_cast<GBA*>(p.controller->thread()->core->board);
			GBASIOLockstepDriver* node = reinterpret_cast<GBASIOLockstepDriver*>(gba->sio.driver);
			m_players[node->d.deviceId(&node->d)] = pid;
		}*/
		break;
#endif
#ifdef M_CORE_GB
	case mPLATFORM_GB:
		if (player(0)->node.gb->id == 1) {
			std::swap(m_players[0], m_players[1]);
		}
		break;
#endif
	case mPLATFORM_NONE:
		break;
	}
}
