/* Copyright (c) 2026 mGBA contributors
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QDialog>
#include <QProcess>
#include <QTimer>

class QAction;
class QLabel;
class QLineEdit;
class QPushButton;
class QSystemTrayIcon;

namespace QGBA {

class MobilePairing : public QDialog {
	Q_OBJECT

public:
	explicit MobilePairing(QWidget* parent);
	~MobilePairing() override;

	void start(bool connectTailscale = false);
	void stop();
	void open();
	void enableTray();

	// One line for Settings: what Willow Mobile is doing now.
	QString summary() const { return m_summary; }

	// Sign-in / launcher serve-only mode: tray + Tailscale Serve, no library window.
	static bool serveOnly();

signals:
	void summaryChanged(const QString& summary);
	void openWillowRequested();
	void quitRequested();

private:
	enum class Status { OFF, STARTING, READY, UNAVAILABLE };

	void setStatus(Status status, const QString& text, const QString& summary = { });
	void updateTray();
	void readUpdates();
	void clearPairing();
	void scheduleRetry();
	void copyLink();

	QProcess m_process;
	QTimer m_retry;
	int m_retryDelay = 0;
	QByteArray m_updates;
	QString m_summary;
	QLabel* m_status;
	QLabel* m_device;
	QLabel* m_qr;
	QWidget* m_linkRow;
	QLineEdit* m_link;
	QPushButton* m_copy;
	QTimer m_copied;
	QPushButton* m_start;
	QPushButton* m_stop;
	QSystemTrayIcon* m_tray = nullptr;
	QAction* m_trayStatus = nullptr;
	QAction* m_trayCopy = nullptr;
	Status m_state = Status::STARTING;
	bool m_stopping = false;
	bool m_reportedError = false;
	bool m_connectAfterFailure = false;
};

}
