/* Copyright (c) 2026 mGBA contributors
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QProcess>
#include <memory>

class QToolButton;

namespace QGBA {

class Action;
class ActionMapper;
class Window;

// Runs a local Ollama model, Codex, or Pi against this window's MCP session
// (tools/mcp/autoplay.mjs).
class AutoPlay : public QObject {
	Q_OBJECT

public:
	AutoPlay(Window* window, ActionMapper* actions, const QString& sessionId);
	~AutoPlay() override;

	void start(const QString& model = { }, const QString& mission = { }, int minutes = 0);
	void stop();
	QJsonObject status() const;
	QJsonArray models() const;
	static bool supportsModel(const QString& model);
	// Model ids and translated labels, in menu order.
	static QList<QPair<QString, QString>> modelList();
	static QString defaultModel() { return QStringLiteral("local"); }

private:
	void readUpdates();
	void setRunning(bool running);
	void showMessage(const QString& message, bool persistent = false);

	Window* m_window;
	QString m_sessionId;
	QProcess m_process;
	QByteArray m_updates;
	QString m_message;
	QString m_mission;
	QString m_activity;
	QString m_model;
	std::shared_ptr<Action> m_action;
	QToolButton* m_button;
	bool m_stopping = false;
	bool m_reportedError = false;
};

}
