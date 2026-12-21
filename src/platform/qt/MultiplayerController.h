/* Copyright (c) 2013-2015 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>

#include <mgba/core/core.h>
#include <mgba/core/lockstep.h>
#include <mgba/internal/gblink.h>
#ifdef M_CORE_GBA
#include <mgba/internal/gba/sio/lockstep.h>
#endif
#ifdef M_CORE_GB
#include <mgba/internal/gb/sio/lockstep.h>
#endif

#include <memory>

struct GBSIOLockstepNode;
struct GBASIOLockstepNode;

namespace QGBA {

class CoreController;

class MultiplayerController : public QObject {
Q_OBJECT

public:
	MultiplayerController();
	~MultiplayerController();

	bool attachGame(CoreController*);
	void detachGame(CoreController*);
	void frameSync(CoreController*);

	int attached();
	int playerId(CoreController*) const;
	int saveId(CoreController*) const;

signals:
	void gameAttached();
	void gameDetached();

private:
	union Node {
		GBSIOLockstepNode* gb;
		GBASIOLockstepDriver* gba;
	};
	struct Player {
		Player(CoreController* controller);

		int id() const;
		bool operator<(const Player&) const;

		CoreController* controller;
		Node node = {nullptr};
		GBASIOGBLinkDriver* gbaGBLink = nullptr;
		GBSIOGBLinkDriver* gbGBLink = nullptr;
		int awake = 1;
		int32_t cyclesPosted = 0;
		unsigned waitMask = 0;
		int saveId = 1;
		int preferredId = 0;
		bool attached = false;
	};
	struct LockstepUser : mLockstepThreadUser {
		MultiplayerController* controller;
		int pid;
	};

	enum LinkMode {
		LINK_NONE,
		LINK_GBA_LOCKSTEP,
		LINK_GB_LOCKSTEP,
		LINK_BRIDGE
	};

	Player* player(int id);
	const Player* player(int id) const;
	Player* lockstepPlayer(int id);
	void fixOrder();
	void refreshPlayerOrder();
	int countPlatform(mPlatform platform) const;
	LinkMode computeLinkModeCounts(int gba, int gb) const;
	void teardownAllLinkDrivers();
	void teardownPlayerDriver(Player& p);
	void setupLinkDrivers();
	void clearBridgeFrameSync();

	union {
		mLockstep m_lockstep;
#ifdef M_CORE_GB
		GBSIOLockstep m_gbLockstep;
#endif
	};

#ifdef M_CORE_GBA
	GBASIOLockstepCoordinator m_gbaCoordinator;
	bool m_gbaCoordinatorInited = false;
#endif

	LinkMode m_linkMode = LINK_NONE;
	struct GBLinkBridge m_gbBridge;
	bool m_gbBridgeActive = false;
	Mutex m_bridgeFrameMutex;
	Condition m_bridgeFrameCond;
	uint64_t m_bridgeFrameCount[2] = {0, 0};
	CoreController* m_bridgeFrameController[2] = {nullptr, nullptr};
	bool m_bridgeFrameSync = false;
	int m_nextPid = 0;
	int m_claimedIds = 0;
	QHash<int, Player> m_pids;
	QList<int> m_players;
	QMutex m_lock;
	QHash<QPair<QString, QString>, int> m_claimedSaves;
};

}
