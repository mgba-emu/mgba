/* Copyright (c) 2026 mGBA contributors
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "AutoPlay.h"
#include <QInputDialog>

#include "ActionMapper.h"
#include "ConfigController.h"
#include "CoreController.h"
#include "Window.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QToolButton>

using namespace QGBA;

namespace {

// Ids match the profiles in tools/mcp/autoplay.mjs.
const struct {
	const char* id;
	const char* label;
	const char* harness; // "local", "codex", or "pi"
} _models[] = {
	{ "local", QT_TRANSLATE_NOOP("QGBA::AutoPlay", "Local · Ollama (Qwen3-VL)"), "local" },
	{ "terra", QT_TRANSLATE_NOOP("QGBA::AutoPlay", "GPT-6.1 Terra (medium)"), "codex" },
	{ "luna", QT_TRANSLATE_NOOP("QGBA::AutoPlay", "GPT-6 Luna (extra high)"), "codex" },
	{ "pi-terra", QT_TRANSLATE_NOOP("QGBA::AutoPlay", "Pi · GPT-6.1 Terra (medium)"), "pi" },
	{ "pi-luna", QT_TRANSLATE_NOOP("QGBA::AutoPlay", "Pi · GPT-6 Luna (extra high)"), "pi" },
};

const char* harnessFor(const QString& model) {
	for (const auto& profile : _models) {
		if (model == QLatin1String(profile.id))
			return profile.harness;
	}
	return "local";
}

QString findProgram(const QString& name, const QString& installedPath) {
	if (!installedPath.isEmpty() && QFileInfo(installedPath).isExecutable())
		return installedPath;
	return QStandardPaths::findExecutable(name);
}

QString runnerScript() {
	const auto script = qEnvironmentVariable("WILLOW_AUTOPLAY_SCRIPT");
	if (QFileInfo(script).isFile())
		return script;
	// Older launchers only set the mobile script, which lives beside the runner.
	const auto mobile = qEnvironmentVariable("WILLOW_MOBILE_SCRIPT");
	const auto sibling = mobile.isEmpty() ? QString() : QFileInfo(mobile).dir().filePath("autoplay.mjs");
	return QFileInfo(sibling).isFile() ? sibling : QString();
}

}

AutoPlay::AutoPlay(Window* window, ActionMapper* actions, const QString& sessionId)
    : QObject(window)
    , m_window(window)
    , m_sessionId(sessionId) {
	// Defer so the action finishes updating its own check state before start() or stop() syncs it.
	m_action = actions->addBooleanAction(
	    tr("Auto Play"), "autoPlay",
	    [this](bool active) { QTimer::singleShot(0, this, [this, active]() { active ? start() : stop(); }); }, "ai");

	actions->addAction(
	    tr("Start mission…"), "startMission",
	    [this]() {
		    if (m_process.state() != QProcess::NotRunning)
			    return showMessage(tr("Stop Auto Play first."));
		    bool ok = false;
		    const auto goal =
		        QInputDialog::getText(m_window, tr("Willow mission"), tr("What should Willow do in the game?"),
				                      QLineEdit::Normal, { }, &ok)
		            .trimmed();
		    if (!ok || goal.isEmpty())
			    return;
		    const int minutes = QInputDialog::getInt(m_window, tr("Mission timer"), tr("Minutes (0 for unlimited)"), 30,
			                                         0, 240, 5, &ok);
		    if (ok)
			    start({ }, goal.left(300), minutes);
	    },
	    "ai");
	actions->addMenu(tr("Auto Play Model"), "autoPlayModel", "ai");
	auto* model = window->config()->addOption("autoPlayModel");
	for (const auto& profile : _models)
		model->addValue(tr(profile.label), profile.id, actions, "autoPlayModel");
	model->connect(
	    [this](const QVariant&) {
		    m_window->config()->write();
		    if (m_process.state() != QProcess::NotRunning)
			    showMessage(tr("Auto Play: the new model applies the next time you start it."));
	    },
	    this);
	const auto initial = window->config()->getOption("autoPlayModel", defaultModel());
	window->config()->setOption("autoPlayModel", supportsModel(initial) ? initial : defaultModel());

	m_button = new QToolButton(window);
	m_button->setCheckable(true);
	m_button->setAutoRaise(true);
	m_button->setText(tr("▶ Auto Play"));
	m_button->setToolTip(tr("Start Auto Play (model under AI → Auto Play Model)"));
	m_button->setAccessibleName(tr("Auto Play"));
	window->statusBar()->addPermanentWidget(m_button);
	connect(m_button, &QToolButton::clicked, this, [this](bool checked) { checked ? start() : stop(); });

	connect(&m_process, &QProcess::readyReadStandardOutput, this, &AutoPlay::readUpdates);
	m_process.setStandardErrorFile(QProcess::nullDevice());
	connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
		if (error != QProcess::FailedToStart)
			return;
		setRunning(false);
		showMessage(tr("Auto Play could not start. Check your Node.js installation."), true);
	});
	connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this, [this](int code) {
		setRunning(false);
		if (m_reportedError)
			return;
		if (code != 0 && !m_stopping)
			showMessage(tr("Auto Play runner exited with code %1.").arg(code), true);
		else
			showMessage(tr("Auto Play is off."));
	});
	connect(window, &Window::gameLoaded, this, [this]() {
		if (m_process.state() == QProcess::NotRunning)
			m_message.clear();
	});
	connect(window, &Window::gameUnloaded, this, &AutoPlay::stop);
	connect(window, &Window::shutdown, this, &AutoPlay::stop);
}

AutoPlay::~AutoPlay() {
	m_process.closeWriteChannel();
	// The runner ends the agent and its MCP server before exiting.
	if (m_process.state() != QProcess::NotRunning && !m_process.waitForFinished(5000)) {
		m_process.kill();
		m_process.waitForFinished(500);
	}
}

void AutoPlay::start(const QString& model, const QString& mission, int minutes) {
	if (m_process.state() != QProcess::NotRunning) {
		setRunning(true);
		return;
	}
	auto fail = [this](const QString& message) {
		setRunning(false);
		showMessage(message, true);
	};
	auto core = m_window->controller();
	if (!core || !core->hasStarted())
		return fail(tr("Auto Play: open a game first."));
	const auto script = runnerScript();
	if (script.isEmpty()) {
#ifdef Q_OS_WIN
		const auto launcher = QStringLiteral("Launch mGBA.cmd");
#else
		const auto launcher = QStringLiteral("Launch mGBA.sh");
#endif
		return fail(tr("Auto Play: open Willow using %1.").arg(launcher));
	}
	const auto node = findProgram("node", QDir(qEnvironmentVariable("ProgramFiles")).filePath("nodejs/node.exe"));
	if (node.isEmpty())
		return fail(tr("Auto Play: install Node.js 20 or newer, then reopen Willow."));
	const auto selectedModel = model.isEmpty() ? m_window->config()->getOption("autoPlayModel", defaultModel()) : model;
	if (!supportsModel(selectedModel))
		return fail(tr("Auto Play: invalid model."));
	// Local talks to Ollama from Node. Pi needs its CLI; Codex needs the Codex CLI.
	QString agent = QStringLiteral("local");
	const auto harness = QLatin1String(harnessFor(selectedModel));
	if (harness == QLatin1String("pi")) {
		agent = findProgram("pi", QDir(qEnvironmentVariable("APPDATA")).filePath("npm/pi.cmd"));
		if (agent.isEmpty())
			return fail(tr("Auto Play: install Pi with \"npm install -g @earendil-works/pi-coding-agent\", then try "
			               "again."));
	} else if (harness == QLatin1String("codex")) {
		agent = findProgram(
		    "codex", QDir(qEnvironmentVariable("LOCALAPPDATA")).filePath("Programs/OpenAI/Codex/bin/codex.exe"));
		if (agent.isEmpty())
			return fail(tr("Auto Play: install Codex and sign in, then try again."));
	}

	m_stopping = false;
	m_reportedError = false;
	m_updates.clear();
	setRunning(true);
	showMessage(tr("Auto Play is starting…"));
	m_model = selectedModel;
	m_mission = mission;
	m_activity.clear();
	auto environment = QProcessEnvironment::systemEnvironment();
	environment.insert("WILLOW_MISSION", mission);
	environment.insert("WILLOW_MINUTES", QString::number(minutes));
	m_process.setProcessEnvironment(environment);
	m_process.start(node, { script, m_sessionId, agent, selectedModel });
}

void AutoPlay::stop() {
	if (m_process.state() == QProcess::NotRunning) {
		setRunning(false);
		return;
	}
	if (m_stopping)
		return;
	m_stopping = true;
	showMessage(tr("Auto Play is stopping…"));
	m_process.closeWriteChannel();
}

QJsonObject AutoPlay::status() const {
	const bool running = m_process.state() != QProcess::NotRunning;
	return { { "running", running },
	         { "stopping", running && m_stopping },
	         { "message", m_message },
	         { "mission", m_mission },
	         { "activity", m_activity },
	         { "model", m_model },
	         { "default_model", m_window->config()->getOption("autoPlayModel", defaultModel()) } };
}

QJsonArray AutoPlay::models() const {
	QJsonArray models;
	for (const auto& [id, label] : modelList())
		models.append(QJsonObject { { "id", id }, { "label", label } });
	return models;
}

QList<QPair<QString, QString>> AutoPlay::modelList() {
	QList<QPair<QString, QString>> models;
	for (const auto& profile : _models)
		models.append({ QString::fromLatin1(profile.id), tr(profile.label) });
	return models;
}

bool AutoPlay::supportsModel(const QString& model) {
	for (const auto& profile : _models) {
		if (model == QLatin1String(profile.id))
			return true;
	}
	return false;
}

void AutoPlay::setRunning(bool running) {
	m_action->setActive(running);
	m_button->setChecked(running);
	m_button->setText(running ? tr("■ Stop Auto Play") : tr("▶ Auto Play"));
	if (!running)
		m_button->setToolTip(tr("Start Auto Play (model under AI → Auto Play Model)"));
}

void AutoPlay::showMessage(const QString& message, bool persistent) {
	m_message = message;
	m_window->statusBar()->showMessage(message, persistent ? 0 : 8000);
	m_button->setToolTip(message);
}

void AutoPlay::readUpdates() {
	m_updates += m_process.readAllStandardOutput();
	if (m_updates.size() > 256 * 1024) {
		m_updates.clear();
		stop();
		return;
	}
	int end;
	while ((end = m_updates.indexOf('\n')) >= 0) {
		const auto update = QJsonDocument::fromJson(m_updates.left(end)).object();
		m_updates.remove(0, end + 1);
		if (m_stopping)
			continue;
		const auto type = update.value("type").toString();
		const auto message = update.value("message").toString();
		if (type == "complete") {
			m_reportedError = true;
			showMessage(message, true);
		} else if (type == "error") {
			m_reportedError = true;
			// Runner errors often already start with "Auto Play".
			showMessage(message.startsWith(QLatin1String("Auto Play")) ? message
			                                                           : tr("Auto Play stopped: %1").arg(message),
			            true);
		} else if (type == "status") {
			showMessage(message, update.value("paused").toBool());
		} else if (type == "activity") {
			m_activity = message.left(200);
			// Keep "Using …" on the button tip only so the status bar is not flickering.
			if (message.startsWith(QLatin1String("Using "))) {
				m_button->setToolTip(tr("Auto Play: %1").arg(message));
				continue;
			}
			showMessage(message.startsWith(QLatin1String("Auto Play")) ? message
			                                                           : tr("Auto Play: %1").arg(message));
		}
	}
}
