/* Copyright (c) 2013-2017 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include "Window.h"
#include "AIController.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QScreen>
#include <QStandardPaths>
#include <QStatusBar>
#include <QWindow>

#ifdef Q_OS_WIN
#include <dwmapi.h>
#endif

#ifdef USE_SQLITE3
#include "ArchiveInspector.h"
#include "library/LibraryController.h"
#endif

#include "AboutScreen.h"
#include "AudioProcessor.h"
#include "AudioProcessorDummy.h"
#include "BattleChipView.h"
#include "CheatsView.h"
#include "ConfigController.h"
#include "CoreController.h"
#include "DebuggerConsole.h"
#include "DebuggerConsoleController.h"
#include "Display.h"
#include "DolphinConnector.h"
#include "ForwarderView.h"
#include "FrameView.h"
#include "GBAApp.h"
#include "GDBController.h"
#include "GDBWindow.h"
#include "GIFView.h"
#include "GameLibrary.h"
#ifdef BUILD_SDL
#include "input/SDLInputDriver.h"
#endif
#include "IOViewer.h"
#include "LoadSaveState.h"
#include "LogView.h"
#include "MapView.h"
#include "MemoryAccessLogView.h"
#include "MemorySearch.h"
#include "MemoryView.h"
#include "MobilePairing.h"
#include "MultiplayerController.h"
#include "ObjView.h"
#include "OverrideView.h"
#include "PaletteView.h"
#include "PlacementControl.h"
#include "PlayerView.h"
#include "PrinterView.h"
#include "ROMInfo.h"
#include "ReportView.h"
#include "SaveConverter.h"
#include "WillowLayout.h"
#ifdef ENABLE_SCRIPTING
#include "scripting/ScriptingView.h"
#endif
#include "SensorView.h"
#include "ShaderSelector.h"
#include "ShortcutController.h"
#include "TileView.h"
#include "VideoProxy.h"
#include "VideoView.h"

#ifdef USE_DISCORD_RPC
#include "DiscordCoordinator.h"
#endif

#include <mgba/core/version.h>
#include <mgba/core/cheats.h>
#ifdef M_CORE_GB
#include <mgba/internal/gb/gb.h>
#include <mgba/internal/gb/video.h>
#endif
#ifdef M_CORE_GBA
#include <mgba/gba/interface.h>
#include <mgba/internal/gba/gba.h>
#endif
#include <mgba/feature/commandline.h>
#include <mgba/internal/gba/input.h>
#include <mgba-util/vfs.h>

#include <mgba-util/convolve.h>

#include "moc_Window.cpp"

using namespace QGBA;

Window::Window(CoreManager* manager, ConfigController* config, int playerId, QWidget* parent)
    : QMainWindow(parent)
    , m_manager(manager)
    , m_logView(new LogView(&m_log, this))
    , m_screenWidget(new WindowBackground())
    , m_gameLibrary(new GameLibrary(this))
    , m_playerView(new PlayerView(this))
    , m_config(config)
    , m_inputController(this)
    , m_shortcutController(new ShortcutController(this))
    , m_playerId(playerId) {
	setFocusPolicy(Qt::StrongFocus);
	setAcceptDrops(true);
	setAttribute(Qt::WA_DeleteOnClose);
	setStyleSheet(QStringLiteral(
	    "QMainWindow { background: #1b1825; }"
	    "QMenuBar { background: #272335; color: #f6f0ec; border-bottom: 1px solid #49415b; padding: 4px; }"
	    "QMenuBar::item { padding: 5px 10px; background: transparent; border-radius: 4px; }"
	    "QMenuBar::item:selected { background: #443954; }"
	    "QMenu { background: #272335; color: #f6f0ec; border: 1px solid #49415b; padding: 5px; }"
	    "QMenu::item { padding: 6px 24px; border-radius: 4px; }"
	    "QMenu::item:selected { background: #443954; }"
	    "QMenu::item:disabled { color: #a29aae; }"
	    "QMenu::separator { height: 1px; background: #49415b; margin: 5px; }"
	    "QStatusBar, QStatusBar QLabel { color: #c5b9cc; }"));
	updateTitle();

	m_logo.setDevicePixelRatio(m_screenWidget->devicePixelRatio());
	m_logo = m_logo; // Free memory left over in old pixmap

#if defined(M_CORE_GBA)
	float i = 2;
#elif defined(M_CORE_GB)
	float i = 3;
#endif
	QVariant multiplier = m_config->getOption("scaleMultiplier");
	if (!multiplier.isNull()) {
		m_frameScale = multiplier.toInt();
		i = m_frameScale;
	}
	m_frameSize = QSize(m_config->getOption("frameWidth", 0).toInt(), m_config->getOption("frameHeight", 0).toInt());
	const auto willowLayout = m_config->getQtOption(WillowLayout::Setting).toString();
	m_gameLibrary->setLayoutMode(willowLayout);
	m_playerView->setLayoutMode(willowLayout);
	const auto changeLayout = [this](const QString& layout) {
		const QSize frameSize = m_display ? m_display->size() : QSize();
		m_gameLibrary->setLayoutMode(layout);
		m_playerView->setLayoutMode(layout);
		m_config->setQtOption(WillowLayout::Setting, layout);
		m_config->write();
		if (centralWidget() == m_playerView && !frameSize.isEmpty() && !isMaximized() && !isFullScreen()) {
			resizeFrame(frameSize);
		}
	};
	connect(m_gameLibrary, &GameLibrary::layoutModeChanged, this, changeLayout);
	connect(m_playerView, &PlayerView::layoutModeChanged, this, changeLayout);
	attachWidget(m_gameLibrary);
	m_gameLibrary->setFolder(m_config->getQtOption(GameLibrary::folderSettingKey()).toString());
	connect(m_gameLibrary, &GameLibrary::folderChanged, this, [this](const QString& folder) {
		m_config->setQtOption(GameLibrary::folderSettingKey(), folder);
		// Persist immediately, not only when the emulator shuts down cleanly.
		m_config->write();
	});
	connect(m_gameLibrary, &GameLibrary::scanFinished, this, &Window::updateDeckGames);
	connect(m_gameLibrary, &GameLibrary::gameSelected, this, [this](const QString& path) {
		if (!m_controller) {
			setController(m_manager->loadGame(path));
		}
	});
	connect(m_gameLibrary, &GameLibrary::openRequested, this, &Window::selectROM);
	connect(m_gameLibrary, &GameLibrary::mobilePairingRequested, this, &Window::showMobilePairing);
	if (m_playerId == 0) {
		// Serve Willow Mobile from startup so the phone can pair without opening the dialog first.
		m_mobilePairing = new MobilePairing(this);
		m_mobilePairing->enableTray();
		connect(this, &Window::shutdown, m_mobilePairing, &MobilePairing::stop);
		connect(m_mobilePairing, &MobilePairing::openWillowRequested, this, &Window::reveal);
		connect(m_mobilePairing, &MobilePairing::quitRequested, this, &Window::quitFromTray);
		QTimer::singleShot(2000, m_mobilePairing, [this]() { m_mobilePairing->start(); });
		// A second Launch mGBA touches this file to raise a serve-only process.
		const QString data =
		    QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath("mgba-willow/ai");
		QDir().mkpath(data);
		const QString showRequest = QDir(data).filePath("show-window");
		m_showRequestWatcher = new QFileSystemWatcher(this);
		auto armShowRequest = [this, showRequest]() {
			if (!QFile::exists(showRequest)) {
				QFile touch(showRequest);
				if (!touch.open(QIODevice::WriteOnly)) {
					return;
				}
			}
			if (!m_showRequestWatcher->files().contains(showRequest)) {
				m_showRequestWatcher->addPath(showRequest);
			}
		};
		armShowRequest();
		connect(m_showRequestWatcher, &QFileSystemWatcher::fileChanged, this, [this, armShowRequest]() {
			reveal();
			armShowRequest();
		});
	}
	connect(m_gameLibrary, &GameLibrary::settingsRequested, this, [this]() { openSettingsWindow(); });
#ifdef USE_SQLITE3
	m_libraryView = new LibraryController(nullptr, ConfigController::configDir() + "/library.sqlite3", m_config);

	ConfigOption* showFilenameInLibrary = m_config->addOption("showFilenameInLibrary");
	showFilenameInLibrary->connect([this](const QVariant& value) {
			m_libraryView->setShowFilename(value.toBool());
	}, this);
	m_config->updateOption("showFilenameInLibrary");
	ConfigOption* libraryStyle = m_config->addOption("libraryStyle");
	libraryStyle->connect([this](const QVariant& value) {
		m_libraryView->setViewStyle(static_cast<LibraryStyle>(value.toInt()));
	}, this);
	m_config->updateOption("libraryStyle");

	connect(m_libraryView, &LibraryController::startGame, [this]() {
		VFile* output = m_libraryView->selectedVFile();
		if (output) {
			QPair<QString, QString> path = m_libraryView->selectedPath();
			setController(m_manager->loadGame(output, path.second, path.first));
		}
	});
#endif
#if defined(M_CORE_GBA)
	QSize minimumSize = QSize(GBA_VIDEO_HORIZONTAL_PIXELS, GBA_VIDEO_VERTICAL_PIXELS);
#elif defined(M_CORE_GB)
	QSize minimumSize = QSize(GB_VIDEO_HORIZONTAL_PIXELS, GB_VIDEO_VERTICAL_PIXELS);
#endif
	setMinimumSize(minimumSize);
	if (i > 0) {
		m_initialSize = minimumSize * i;
	} else {
		m_initialSize = minimumSize * 2;
	}
	setLogo();

	connect(this, &Window::shutdown, m_logView, &QWidget::hide);
	connect(&m_fpsTimer, &QTimer::timeout, this, &Window::showFPS);
	connect(&m_focusCheck, &QTimer::timeout, this, &Window::focusCheck);
	connect(&m_inputController, &InputController::profileLoaded, m_shortcutController, &ShortcutController::loadProfile);

	m_log.setLevels(mLOG_WARN | mLOG_ERROR | mLOG_FATAL);
	m_log.load(m_config);
	m_fpsTimer.setInterval(FPS_TIMER_INTERVAL);
	m_focusCheck.setInterval(200);
	m_mustRestart.setInterval(MUST_RESTART_TIMEOUT);
	m_mustRestart.setSingleShot(true);
	m_mustReset.setInterval(MUST_RESTART_TIMEOUT);
	m_mustReset.setSingleShot(true);

#ifdef BUILD_SDL
	m_inputController.addInputDriver(std::make_shared<SDLInputDriver>(&m_inputController));
#if SDL_VERSION_ATLEAST(2, 0, 0)
	m_inputController.setGamepadDriver(SDL_BINDING_CONTROLLER);
	m_inputController.setSensorDriver(SDL_BINDING_CONTROLLER);
#else
	m_inputController.setGamepadDriver(SDL_BINDING_BUTTON);
	m_inputController.setSensorDriver(SDL_BINDING_BUTTON);
#endif
#endif

	m_shortcutController->setConfigController(m_config);
	m_shortcutController->setActionMapper(&m_actions);
	setupMenu(menuBar());
	setupOptions();
	connect(m_playerView, &PlayerView::settingsRequested, this, [this]() { openSettingsWindow(); });
	connect(m_playerView, &PlayerView::gamesRequested, this,
	        [this]() { m_actions.getAction("gameLibrary")->trigger(); });
	connect(m_playerView, &PlayerView::deckGameRequested, this, [this](const QString& id) {
		const auto previous = m_controller;
		if (!previous) {
			return;
		}
		QMessageBox confirm(QMessageBox::Question, tr("Switch game?"),
		                    tr("Switching closes the current game. Save in-game before you switch."),
		                    QMessageBox::Cancel, this);
		const auto* switchGame = confirm.addButton(tr("Switch game"), QMessageBox::AcceptRole);
		confirm.setDefaultButton(QMessageBox::Cancel);
		confirm.exec();
		if (confirm.clickedButton() != switchGame || m_controller != previous) {
			return;
		}
		const auto path = m_gameLibrary->gamePath(id);
		if (!path.isEmpty() && QFileInfo(path).isFile()) {
			setController(m_manager->loadGame(path));
		} else {
			m_gameLibrary->refresh();
		}
	});
	auto autoPlay = m_actions.getAction("autoPlay");
	connect(m_playerView, &PlayerView::autoPlayRequested, this,
	        [autoPlay]() { autoPlay->trigger(!autoPlay->isActive()); });
	connect(autoPlay.get(), &Action::activated, m_playerView, &PlayerView::setAutoPlayRunning);
	connect(m_playerView, &PlayerView::pauseRequested, this,
	        [this](bool paused) { m_actions.getAction("pause")->trigger(paused); });
	connect(statusBar(), &QStatusBar::messageChanged, m_playerView, &PlayerView::setStatus);
	connect(this, &Window::paused, m_playerView, &PlayerView::setPaused);
	connect(m_playerView, &PlayerView::keysChanged, this, [this](unsigned keys) {
		if (m_controller) {
			m_controller->setScreenKeys(keys);
		}
	});
	setContextMenuPolicy(Qt::CustomContextMenu);
	connect(this, &QWidget::customContextMenuRequested, [this](const QPoint& pos) {
		m_actions.exec(mapToGlobal(pos));
	});
}

Window::~Window() {
	delete m_logView;
	delete m_gameLibrary;

#ifdef USE_SQLITE3
	delete m_libraryView;
#endif
}

void Window::argumentsPassed() {
	const mArguments* args = m_config->args();

	if (args->patch) {
		m_pendingPatch = args->patch;
	}

	if (args->savestate) {
		m_pendingState = args->savestate;
	}

#ifdef ENABLE_GDB_STUB
	if (args->debugGdb) {
		if (!m_gdbController) {
			m_gdbController = new GDBController(this);
		}
		if (m_controller) {
			m_gdbController->setController(m_controller);
		}
		m_gdbController->attach();
		m_gdbController->listen();
	}
#endif

#ifdef ENABLE_DEBUGGERS
	if (args->debugCli) {
		consoleOpen();
	}
#endif

	if (m_config->graphicsOpts()->multiplier > 0) {
		m_frameScale = m_config->graphicsOpts()->multiplier;

#if defined(M_CORE_GBA)
		QSize size(GBA_VIDEO_HORIZONTAL_PIXELS, GBA_VIDEO_VERTICAL_PIXELS);
#elif defined(M_CORE_GB)
		QSize size(GB_VIDEO_HORIZONTAL_PIXELS, GB_VIDEO_VERTICAL_PIXELS);
#endif
		m_initialSize = size * m_frameScale;
	}

	if (args->fname) {
		setController(m_manager->loadGame(args->fname));
	}

	if (m_config->graphicsOpts()->fullscreen) {
		enterFullScreen();
	}
}

QSize Window::contentSize(bool fallback) const {
	QSize size;
	if (size.isEmpty() && m_display) {
		size = m_display->contentSize();
	}
	if (size.isEmpty() && m_controller) {
		size = m_controller->screenDimensions();
	}
	if (size.isEmpty() && fallback) {
#if defined(M_CORE_GBA)
		return QSize(GBA_VIDEO_HORIZONTAL_PIXELS, GBA_VIDEO_VERTICAL_PIXELS);
#elif defined(M_CORE_GB)
		return QSize(GB_VIDEO_HORIZONTAL_PIXELS, GB_VIDEO_VERTICAL_PIXELS);
#endif
	}
	return size;
}

void Window::resizeFrame(const QSize& size, bool force) {
	QSize newSize(size);
	const bool library = centralWidget() == m_gameLibrary;
	const bool locked = m_config->getOption("lockFrameSize").toInt();
	if (force || library || !locked) {
		if (!library) {
			m_savedSize = size;
			if (!locked) {
				m_frameSize = size;
			}
		}
		if (centralWidget() == m_playerView) {
			newSize += m_playerView->chromeSize();
		}
		if (windowHandle()) {
			QRect geom = windowHandle()->screen()->availableGeometry();
			if (newSize.width() > geom.width()) {
				newSize.setWidth(geom.width());
			}
			if (newSize.height() > geom.height()) {
				newSize.setHeight(geom.height());
			}
		}
		newSize += this->size();
		newSize -= centralWidget()->size();
		if (!isFullScreen()) {
			resize(newSize);
		}
	}
	// Restoring the player window must not replace a separately locked video scale.
	if (!library && (!locked || !force)) {
		recalculateFrameSize(size);
	}
}

void Window::updateMultiplayerStatus(bool canOpenAnother) {
	m_multiWindow->setEnabled(canOpenAnother);
	multiplayerChanged();
}

void Window::updateMultiplayerActive(bool active) {
	m_multiActive = active;
	updateMute();
}

void Window::setConfig(ConfigController* config) {
	m_config = config;
}

void Window::loadConfig() {
	const mCoreOptions* opts = m_config->options();
	reloadConfig();

	if (opts->width && opts->height) {
		m_initialSize = QSize(opts->width, opts->height);
	}

	if (opts->fullscreen) {
		enterFullScreen();
	}

	m_mruFiles = m_config->getMRU();
	updateMRU();

	m_inputController.setConfiguration(m_config);

	if (!m_config->getList("autorunSettings").isEmpty()) {
		ensureScripting();
	}
}

void Window::reloadConfig() {
	const mCoreOptions* opts = m_config->options();

	m_log.setLevels(opts->logLevel);

	if (m_controller) {
		m_controller->loadConfig(m_config);
		if (m_audioProcessor) {
			m_audioProcessor->configure(m_config);
		}
		updateMute();
		m_display->resizeContext();
	}

	GBAApp::app()->setScreensaverSuspendable(opts->suspendScreensaver);
}

void Window::saveConfig() {
	m_inputController.saveConfiguration();
	m_config->write();
}

QString Window::getFiltersArchive() const {
	QStringList filters;

	QStringList formats{
#if defined(USE_LIBZIP) || defined(USE_MINIZIP)
		"*.zip",
#endif
#ifdef USE_LZMA
		"*.7z",
#endif
	};
	filters.append(tr("Archives (%1)").arg(formats.join(QChar(' '))));
	return filters.join(";;");
}

void Window::selectROM() {
	QString filename = GBAApp::app()->getOpenFileName(this, tr("Select ROM"), romFilters(true));
	if (!filename.isEmpty()) {
		setController(m_manager->loadGame(filename));
	}
}

void Window::bootBIOS() {
	QString bios(m_config->getOption("gba.bios"));
	if (bios.isEmpty()) {
		bios = m_config->getOption("bios");
	}
	setController(m_manager->loadBIOS(mPLATFORM_GBA, bios));
}

#ifdef USE_SQLITE3
void Window::selectROMInArchive() {
	QString filename = GBAApp::app()->getOpenFileName(this, tr("Select ROM"), getFiltersArchive());
	if (filename.isEmpty()) {
		return;
	}
	ArchiveInspector* archiveInspector = new ArchiveInspector(filename);
	connect(archiveInspector, &QDialog::accepted, [this,  archiveInspector]() {
		VFile* output = archiveInspector->selectedVFile();
		QPair<QString, QString> path = archiveInspector->selectedPath();
		if (output) {
			setController(m_manager->loadGame(output, path.second, path.first));
		}
		archiveInspector->close();
	});
	archiveInspector->setAttribute(Qt::WA_DeleteOnClose);
	archiveInspector->show();
}

void Window::addDirToLibrary() {
	QString folder = GBAApp::app()->getOpenDirectoryName(this, tr("Select folder"));
	if (!folder.isEmpty()) {
		m_libraryView->addDirectory(folder);
	}
}
#endif

void Window::replaceROM() {
	QString filename = GBAApp::app()->getOpenFileName(this, tr("Select ROM"), romFilters());
	if (!filename.isEmpty()) {
		m_controller->replaceGame(filename);
	}
}

void Window::selectSave(bool temporary) {
	QStringList formats{"*.sav"};
	QString filter = tr("Save games (%1)").arg(formats.join(QChar(' ')));
	QString filename = GBAApp::app()->getOpenFileName(this, tr("Select save game"), filter);
	if (!filename.isEmpty()) {
		m_controller->loadSave(filename, temporary);
	}
}

void Window::selectState(bool load) {
	QStringList formats{"*.ss0", "*.ss1", "*.ss2", "*.ss3", "*.ss4", "*.ss5", "*.ss6", "*.ss7", "*.ss8", "*.ss9"};
	QString filter = tr("mGBA save state files (%1)").arg(formats.join(QChar(' ')));
	if (load) {
		QString filename = GBAApp::app()->getOpenFileName(this, tr("Select save state"), filter);
		if (!filename.isEmpty()) {
			m_controller->loadState(filename);
		}
	} else {
		QString filename = GBAApp::app()->getSaveFileName(this, tr("Select save state"), filter);
		if (!filename.isEmpty()) {
			m_controller->saveState(filename);
		}
	}
}

void Window::multiplayerChanged() {
	if (!m_controller) {
		return;
	}
	int attached = 1;
	MultiplayerController* multiplayer = m_controller->multiplayerController();
	if (multiplayer) {
		attached = multiplayer->attached();
		m_playerId = multiplayer->playerId(m_controller.get());
	}
	for (auto& action : m_nonMpActions) {
		action->setEnabled(attached < 2);
	}
}

void Window::selectPatch() {
	QString filename = GBAApp::app()->getOpenFileName(this, tr("Select patch"), tr("Patches (*.ips *.ups *.bps)"));
	if (!filename.isEmpty()) {
		if (m_controller) {
			m_controller->loadPatch(filename);
		} else {
			m_pendingPatch = filename;
		}
	}
}

void Window::scanCard() {
	QStringList filenames = GBAApp::app()->getOpenFileNames(this, tr("Select e-Reader dotcode"), tr("e-Reader card (*.raw *.bin *.bmp)"));
	for (QString& filename : filenames) {
		m_controller->scanCard(filename);
	}
}

void Window::parseCard() {
#ifdef USE_FFMPEG
	QStringList filenames = GBAApp::app()->getOpenFileNames(this, tr("Select e-Reader card images"), tr("Image file (*.png *.jpg *.jpeg)"));
	QMessageBox* dialog = new QMessageBox(QMessageBox::Information, tr("Conversion finished"),
	                                      QString("oh"), QMessageBox::Ok);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	auto status = std::make_shared<QPair<int, int>>(0, filenames.size());
	GBAApp::app()->submitWorkerJob([filenames, status]() {
		int success = 0;
		for (QString filename : filenames) {
			if (filename.isEmpty()) {
				continue;
			}
			QImage image(filename);
			if (image.isNull()) {
				continue;
			}
			EReaderScan* scan;
			switch (image.depth()) {
			case 8:
				scan = EReaderScanLoadImage8(image.constBits(), image.width(), image.height(), image.bytesPerLine());
				break;
			case 24:
				scan = EReaderScanLoadImage(image.constBits(), image.width(), image.height(), image.bytesPerLine());
				break;
			case 32:
				scan = EReaderScanLoadImageA(image.constBits(), image.width(), image.height(), image.bytesPerLine());
				break;
			default:
				continue;
			}
			QFileInfo ofile(filename);
			if (EReaderScanCard(scan)) {
				QString ofilename = ofile.path() + QDir::separator() + ofile.baseName() + ".raw";
				EReaderScanSaveRaw(scan, ofilename.toUtf8().constData(), false);
				++success;
			}
			EReaderScanDestroy(scan);
		}
		status->first = success;
	}, [dialog, status]() {
		if (status->second == 0) {
			return;
		}
		dialog->setText(tr("%1 of %2 e-Reader cards converted successfully.").arg(status->first).arg(status->second));
		dialog->show();
	});
#endif
}

void Window::openView(QWidget* widget) {
	connect(this, &Window::shutdown, widget, &QWidget::close);
	widget->setAttribute(Qt::WA_DeleteOnClose);
	widget->show();
}

void Window::showMenu(bool show) {
	if (auto hideMenu = m_actions.getAction("hideMenu")) {
		hideMenu->setActive(!show);
	}
	menuBar()->setVisible(show);
}

void Window::loadCamImage() {
	QString filename = GBAApp::app()->getOpenFileName(this, tr("Select image"), tr("Image file (*.png *.gif *.jpg *.jpeg);;All files (*)"));
	if (!filename.isEmpty()) {
		m_inputController.loadCamImage(filename);
	}
}

void Window::importSharkport() {
	QString filename = GBAApp::app()->getOpenFileName(this, tr("Select save"), tr("GameShark saves (*.gsv *.sps *.xps)"));
	if (!filename.isEmpty()) {
		m_controller->importSharkport(filename);
	}
}

void Window::exportSharkport() {
	QString filename = GBAApp::app()->getSaveFileName(this, tr("Select save"), tr("GameShark saves (*.sps *.xps)"));
	if (!filename.isEmpty()) {
		m_controller->exportSharkport(filename);
	}
}

void Window::openSettingsWindow() {
	openSettingsWindow(SettingsView::Page::WILLOW);
}

void Window::openSettingsWindow(SettingsView::Page page) {
	SettingsView* settingsWindow = new SettingsView(m_config, &m_inputController, m_shortcutController, &m_log);
#if defined(BUILD_GL) || defined(BUILD_GLES2)
	if (m_display->supportsShaders()) {
		settingsWindow->setShaderSelector(m_shaderView.get());
	}
#endif
	connect(settingsWindow, &SettingsView::displayDriverChanged, this, &Window::reloadDisplayDriver);
	connect(settingsWindow, &SettingsView::audioDriverChanged, this, &Window::reloadAudioDriver);
	connect(settingsWindow, &SettingsView::cameraDriverChanged, this, &Window::mustReset);
	connect(settingsWindow, &SettingsView::cameraChanged, &m_inputController, &InputController::setCamera);
	connect(settingsWindow, &SettingsView::videoRendererChanged, this, &Window::changeRenderer);
	connect(settingsWindow, &SettingsView::languageChanged, this, &Window::mustRestart);
	connect(settingsWindow, &SettingsView::pathsChanged, this, &Window::reloadConfig);
#ifdef USE_SQLITE3
	connect(settingsWindow, &SettingsView::libraryCleared, m_libraryView, &LibraryController::clear);
#endif
#ifdef ENABLE_SCRIPTING
	connect(settingsWindow, &SettingsView::openAutorunScripts, this, [this]() {
		ensureScripting();
		m_scripting->openAutorunEdit();
	});
#endif
	connect(this, &Window::shaderSelectorAdded, settingsWindow, &SettingsView::setShaderSelector);
	connect(settingsWindow, &SettingsView::romFolderChanged, m_gameLibrary, &GameLibrary::setFolder);
	connect(settingsWindow, &SettingsView::mobilePairingRequested, this, &Window::showMobilePairing);
	if (m_mobilePairing) {
		settingsWindow->setMobileStatus(m_mobilePairing->summary());
		connect(m_mobilePairing, &MobilePairing::summaryChanged, settingsWindow, &SettingsView::setMobileStatus);
	}
	openView(settingsWindow);
	settingsWindow->selectPage(page);
}

void Window::startVideoLog() {
	QString filename = GBAApp::app()->getSaveFileName(this, tr("Select video log"), tr("Video logs (*.mvl)"));
	if (!filename.isEmpty()) {
		m_controller->startVideoLog(filename);
	}
}

template <typename T, typename... A>
std::function<void()> Window::openTView(A... arg) {
	return [=]() {
		T* view = new T(arg...);
		openView(view);
	};
}

template <typename T, typename... A>
std::function<void()> Window::openControllerTView(A... arg) {
	return [=]() {
		T* view = new T(m_controller, arg...);
		connect(m_controller.get(), &CoreController::stopping, view, &QWidget::close);
		openView(view);
	};
}

template <typename T, typename... A>
std::function<void()> Window::openNamedTView(QPointer<T>* name, bool keepalive, A... arg) {
	return [=]() {
		if (!*name) {
			*name = new T(arg...);
			connect(this, &Window::shutdown, name->data(), &QWidget::close);
			if (!keepalive) {
				(*name)->setAttribute(Qt::WA_DeleteOnClose);
			}
		}
		(*name)->show();
		(*name)->activateWindow();
		(*name)->raise();
	};
}

template <typename T, typename... A>
std::function<void()> Window::openNamedControllerTView(QPointer<T>* name, bool keepalive, A... arg) {
	return [=]() {
		if (!*name) {
			*name = new T(m_controller, arg...);
			connect(m_controller.get(), &CoreController::stopping, name->data(), &QWidget::close);
			connect(this, &Window::shutdown, name->data(), &QWidget::close);
			if (!keepalive) {
				(*name)->setAttribute(Qt::WA_DeleteOnClose);
			}
		}
		(*name)->show();
		(*name)->activateWindow();
		(*name)->raise();
	};
}

#ifdef ENABLE_GDB_STUB
void Window::gdbOpen() {
	if (!m_gdbController) {
		m_gdbController = new GDBController(this);
	}
	GDBWindow* window = new GDBWindow(m_gdbController);
	m_gdbController->setController(m_controller);
	connect(m_controller.get(), &CoreController::stopping, window, &QWidget::close);
	openView(window);
}
#endif

#ifdef ENABLE_DEBUGGERS
void Window::consoleOpen() {
	if (!m_console) {
		m_console = new DebuggerConsoleController(this);
	}
	DebuggerConsole* window = new DebuggerConsole(m_console);
	if (m_controller) {
		m_console->setController(m_controller);
	}
	openView(window);
}
#endif

#ifdef ENABLE_SCRIPTING
void Window::scriptingOpen() {
	ensureScripting();
	ScriptingView* view = new ScriptingView(m_scripting.get(), m_config);
	openView(view);
}
#endif

void Window::keyPressEvent(QKeyEvent* event) {
	if (event->isAutoRepeat()) {
		QWidget::keyPressEvent(event);
		return;
	}
	int key = m_inputController.mapKeyboard(event->key());
	if (key == -1) {
		QWidget::keyPressEvent(event);
		return;
	}
	if (m_controller) {
		m_controller->addKey(key);
	}
	event->accept();
}

void Window::keyReleaseEvent(QKeyEvent* event) {
	if (event->isAutoRepeat()) {
		QWidget::keyReleaseEvent(event);
		return;
	}
	int key = m_inputController.mapKeyboard(event->key());
	if (key == -1) {
		QWidget::keyReleaseEvent(event);
		return;
	}
	if (m_controller) {
		m_controller->clearKey(key);
	}
	event->accept();
}

void Window::setFrameSize(int scale) {
	auto setSize = m_frameSizes[scale];
	const QSize size = contentSize(true) * scale;
	if (centralWidget() == m_gameLibrary) {
		// Apply the choice to the next game without resizing the library.
		m_savedSize = size;
		recalculateFrameSize(size);
		return;
	}
	bool lockFrameSize = m_config->getOption("lockFrameSize").toInt();
	if (!lockFrameSize) {
		if (isFullScreen()) {
			exitFullScreen();
		} else {
			showNormal();
		}
	}
	resizeFrame(size);
	if (lockFrameSize) {
		m_display->setMaximumScale(scale);
	}
	setSize->setActive(true);
}

void Window::recalculateFrameSize(const QSize& size) {
	if (!m_wasOpened) {
		return;
	}

	int factor = -1;
	QSize baseSize(contentSize(true));
	if (!baseSize.isEmpty() && size.width() % baseSize.width() == 0 && size.height() % baseSize.height() == 0 && size.width() / baseSize.width() == size.height() / baseSize.height()) {
		factor = size.width() / baseSize.width();
	}

	m_frameScale = factor;
	m_config->setOption("scaleMultiplier", factor);
	for (QMap<int, std::shared_ptr<Action>>::iterator iter = m_frameSizes.begin(); iter != m_frameSizes.end(); ++iter) {
		std::shared_ptr<Action> frameSize = iter.value();
		frameSize->setActive(iter.key() == factor);
	}
}

void Window::resizeEvent(QResizeEvent*) {
	m_config->setOption("fullscreen", isFullScreen());
	if (!centralWidget() || centralWidget() == m_gameLibrary || isFullScreen()) {
		return;
	}
	if (m_config->getOption("lockFrameSize").toInt()) {
		return;
	}
	QSize newSize = centralWidget() == m_playerView && m_display ? m_display->size() : centralWidget()->size();
	m_savedSize = newSize;
	m_config->setOption("height", newSize.height());
	m_config->setOption("width", newSize.width());
	recalculateFrameSize(newSize);
}

void Window::showEvent(QShowEvent* event) {
	if (m_wasOpened) {
		if (event->spontaneous() && m_controller) {
			focusCheck();
			if (m_config->getOption("pauseOnMinimize").toInt() && m_autoresume) {
				m_controller->setPaused(false);
				m_autoresume = false;
			}

			if (m_config->getOption("muteOnMinimize").toInt()) {
				m_minimizedMute = false;
				updateMute();
			}
		}
		return;
	}
	m_wasOpened = true;
#ifdef Q_OS_WIN
	HWND hwnd = reinterpret_cast<HWND>(winId());
	DWM_WINDOW_CORNER_PREFERENCE cornerPref = DWMWCP_ROUND;
	DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));
	BOOL darkMode = TRUE;
	DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkMode, sizeof(darkMode));
#endif
	if (centralWidget() == m_gameLibrary) {
		QSize librarySize = m_config->getQtOption("gameLibrarySize").toSize();
		resizeFrame(librarySize.isValid() ? librarySize : m_gameLibrary->sizeHint());
	} else if (m_initialSize.isValid()) {
		resizeFrame(m_initialSize, true);
	}
	QVariant windowPos = m_config->getQtOption("windowPos", m_playerId > 0 ? QString("player%0").arg(m_playerId) : QString());
	bool maximized = m_config->getQtOption("maximized").toBool();
	QRect geom = windowHandle()->screen()->availableGeometry();
	if (!windowPos.isNull() && geom.contains(windowPos.toPoint())) {
		move(windowPos.toPoint());
	} else {
		QRect rect = frameGeometry();
		rect.moveCenter(geom.center());
		move(rect.topLeft());
	}
	if (maximized) {
		showMaximized();
	}
	if (m_fullscreenOnStart) {
		enterFullScreen();
		m_fullscreenOnStart = false;
	}
	reloadDisplayDriver();
	setFocus();
}

void Window::hideEvent(QHideEvent* event) {
	if (!event->spontaneous()) {
		return;
	}
	if (!m_controller) {
		return;
	}

	if (m_config->getOption("pauseOnMinimize").toInt() && !m_controller->aiControl() && !m_controller->isPaused()) {
		m_autoresume = true;
		m_controller->setPaused(true);
	}
	if (m_config->getOption("muteOnMinimize").toInt()) {
		m_minimizedMute = true;
		updateMute();
	}
}

void Window::reveal() {
	setWindowState(windowState() & ~Qt::WindowMinimized);
	show();
	raise();
	activateWindow();
}

void Window::quitFromTray() {
	m_trayQuit = true;
	qunsetenv("WILLOW_SERVE_ONLY");
	QApplication::setQuitOnLastWindowClosed(true);
	close();
	// If a ROM is still stopping, gameStopped will close again; quit with the last window then.
	if (!m_pendingClose) {
		QApplication::quit();
	}
}

void Window::closeEvent(QCloseEvent* event) {
	// Serve-only: return to the tray and keep Tailscale Serve, unless the user chose Quit.
	// Do not emit shutdown here — that would stop Willow Mobile while the process stays up.
	if (MobilePairing::serveOnly() && !m_trayQuit) {
		if (m_controller) {
			event->ignore();
			if (!m_pendingClose) {
				m_pendingClose = true;
				m_controller->stop();
			}
			return;
		}
		// Includes the deferred close after gameStopped while a ROM was open.
		m_pendingClose = false;
		hide();
		event->ignore();
		return;
	}
	emit shutdown();
	m_config->setQtOption("windowPos", pos(), m_playerId > 0 ? QString("player%0").arg(m_playerId) : QString());
	m_config->setQtOption("maximized", isMaximized());
	if (centralWidget() == m_gameLibrary && !isFullScreen() && !isMaximized()) {
		m_config->setQtOption("gameLibrarySize", m_gameLibrary->size());
	}

	QSize size = contentSize(true);
	if (m_frameScale > 0 && !size.isEmpty()) {
		m_config->setOption("height", size.height() * m_frameScale);
		m_config->setOption("width", size.width() * m_frameScale);
	}
	saveConfig();
	if (m_controller) {
		event->ignore();
		m_pendingClose = true;
	} else {
		m_pendingClose = false;
		m_display.reset();
	}
}

void Window::focusInEvent(QFocusEvent*) {
	for (Window* window : GBAApp::app()->windows()) {
		if (window != this) {
			window->updateMultiplayerActive(false);
		} else {
			updateMultiplayerActive(true);
		}
	}
	if (m_display) {
		m_display->forceDraw();
	}
}

void Window::focusOutEvent(QFocusEvent*) {
}

void Window::dragEnterEvent(QDragEnterEvent* event) {
	if (event->mimeData()->hasFormat("text/uri-list")) {
		event->acceptProposedAction();
	}
}

void Window::dropEvent(QDropEvent* event) {
	QString uris = event->mimeData()->data("text/uri-list");
	uris = uris.trimmed();
	if (uris.contains("\n")) {
		// Only one file please
		return;
	}
	QUrl url(uris);
	if (!url.isLocalFile()) {
		// No remote loading
		return;
	}
	event->accept();
	setController(m_manager->loadGame(url.toLocalFile()));
}

void Window::changeEvent(QEvent* event) {
	QMainWindow::changeEvent(event);
	if (event->type() == QEvent::ActivationChange && !isActiveWindow()) {
		m_playerView->releaseKeys();
	}
	if (event->type() == QEvent::WindowStateChange) {
		updatePlayerMode();
#ifndef Q_OS_MAC
		if (isFullScreen()) {
			showMenu(!m_controller || m_controller->isPaused());
		}
#endif
	}
}

void Window::enterFullScreen() {
	if (!isVisible()) {
		m_fullscreenOnStart = true;
		return;
	}
	if (isFullScreen()) {
		return;
	}
	showFullScreen();
#ifndef Q_OS_MAC
	if (m_controller && !m_controller->isPaused()) {
		showMenu(false);
	}
#endif
}

void Window::exitFullScreen() {
	showMenu(true);
	if (!isFullScreen()) {
		return;
	}
	centralWidget()->unsetCursor();
	showNormal();
}

void Window::toggleFullScreen() {
	if (isFullScreen()) {
		exitFullScreen();
	} else {
		enterFullScreen();
	}
}

void Window::gameStarted() {
	for (auto& action : m_gameActions) {
		action->setEnabled(true);
	}
	for (auto action = m_platformActions.begin(); action != m_platformActions.end(); ++action) {
		action.value()->setEnabled(m_controller->platform() == action.key());
	}
	m_config->updateOption("lockIntegerScaling");
	m_config->updateOption("lockAspectRatio");
	m_config->updateOption("interframeBlending");
	m_config->updateOption("resampleVideo");
	m_playerView->setGameTitle(m_controller->title());
	m_playerView->setPaused(m_controller->isPaused());
	m_playerView->setEffectiveKeys(0);
	updateDeckGames();
	const QSize frameSize = m_savedSize.isValid() ? m_savedSize : m_initialSize;
	attachWidget(m_playerView);
	if (!isMaximized() && frameSize.isValid()) {
		resizeFrame(frameSize, true);
	}
	setFocus();

#ifndef Q_OS_MAC
	if (isFullScreen()) {
		showMenu(false);
	}
#endif

	reloadAudioDriver();
	multiplayerChanged();
	updateTitle();

	m_hitUnimplementedBiosCall = false;
	if (m_config->getOption("showFps", "1").toInt()) {
		m_fpsTimer.start();
		m_frameTimer.start();
	}
	m_focusCheck.start();
	if (isFullScreen() && m_display->underMouse()) {
		m_display->setCursor(Qt::BlankCursor);
	}

	CoreController::Interrupter interrupter(m_controller);
	mCore* core = m_controller->thread()->core;
	m_actions.clearMenu("videoLayers");
	m_actions.clearMenu("audioChannels");
	const mCoreChannelInfo* videoLayers;
	const mCoreChannelInfo* audioChannels;
	size_t nVideo = core->listVideoLayers(core, &videoLayers);
	size_t nAudio = core->listAudioChannels(core, &audioChannels);

	if (nVideo) {
		for (size_t i = 0; i < nVideo; ++i) {
			auto action = m_actions.addBooleanAction(videoLayers[i].visibleName, QString("videoLayer.%1").arg(videoLayers[i].internalName), [this, videoLayers, i](bool enable) {
				m_controller->thread()->core->enableVideoLayer(m_controller->thread()->core, videoLayers[i].id, enable);
			}, "videoLayers");
			action->setActive(true);
		}
	}
	if (nAudio) {
		for (size_t i = 0; i < nAudio; ++i) {
			auto action = m_actions.addBooleanAction(audioChannels[i].visibleName, QString("audioChannel.%1").arg(audioChannels[i].internalName), [this, audioChannels, i](bool enable) {
				m_controller->thread()->core->enableAudioChannel(m_controller->thread()->core, audioChannels[i].id, enable);
			}, "audioChannels");
			action->setActive(true);
		}
	}
	interrupter.resume();

	m_actions.rebuildMenu(menuBar(), this, *m_shortcutController);

#ifdef M_CORE_GBA
	if (m_controller->platform() == mPLATFORM_GBA) {
		QVariant eCardList = m_config->takeArgvOption(QString("ecard"));
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
		if (eCardList.canConvert(QMetaType::QStringList)) {
#else
		if (QMetaType::canConvert(eCardList.metaType(), QMetaType(QMetaType::QStringList))) {
#endif
			m_controller->scanCards(eCardList.toStringList());
		}
	}
#endif

#ifdef USE_DISCORD_RPC
	DiscordCoordinator::gameStarted(m_controller);
#endif
	emit gameLoaded();
}

void Window::gameStopped() {
	emit gameUnloaded();
	for (auto& action : m_platformActions) {
		action->setEnabled(true);
	}
	for (auto& action : m_nonMpActions) {
		action->setEnabled(true);
	}
	for (auto& action : m_gameActions) {
		action->setEnabled(false);
		action->setActive(false);
	}
	setWindowFilePath(QString());

	m_actions.clearMenu("videoLayers");
	m_actions.clearMenu("audioChannels");

	m_fpsTimer.stop();
	m_focusCheck.stop();

	if (m_audioProcessor) {
		m_audioProcessor->stop();
		m_audioProcessor.reset();
	}
	m_display->stopDrawing();
	setLogo();
	if (m_display) {
#ifdef M_CORE_GB
		m_display->setMinimumSize(GB_VIDEO_HORIZONTAL_PIXELS, GB_VIDEO_VERTICAL_PIXELS);
#elif defined(M_CORE_GBA)
		m_display->setMinimumSize(GBA_VIDEO_HORIZONTAL_PIXELS, GBA_VIDEO_VERTICAL_PIXELS);
#endif
	}

	m_cleanupController = std::move(m_controller);
	detachWidget();
	updateTitle();

	if (m_pendingClose) {
#ifdef ENABLE_SCRIPTING
		std::shared_ptr<VideoProxy> proxy = m_display->videoProxy();
		if (m_scripting && proxy) {
			m_scripting->setVideoBackend(nullptr);
		}
#endif
		m_cleanupDisplay = std::move(m_display);
		close();
	}
	QTimer::singleShot(0, this, &Window::delayedCleanup);
#ifndef Q_OS_MAC
	showMenu(true);
#endif

#ifdef USE_DISCORD_RPC
	DiscordCoordinator::gameStopped();
#endif

	emit paused(false);
}

void Window::gameCrashed(const QString& errorMessage) {
	QMessageBox* crash = new QMessageBox(QMessageBox::Critical, tr("Crash"),
	                                     tr("The game has crashed with the following error:\n\n%1").arg(errorMessage),
	                                     QMessageBox::Ok, this, Qt::Sheet);
	crash->setAttribute(Qt::WA_DeleteOnClose);
	crash->show();
}

void Window::gameFailed() {
	QMessageBox* fail = new QMessageBox(QMessageBox::Warning, tr("Couldn't Start"),
	                                    tr("Could not start game."),
	                                    QMessageBox::Ok, this, Qt::Sheet);
	fail->setAttribute(Qt::WA_DeleteOnClose);
	fail->show();
}

void Window::unimplementedBiosCall(int) {
	// TODO: Mention which call?
	if (m_hitUnimplementedBiosCall) {
		return;
	}
	m_hitUnimplementedBiosCall = true;

	QMessageBox* fail = new QMessageBox(
	    QMessageBox::Warning, tr("Unimplemented BIOS call"),
	    tr("This game uses a BIOS call that is not implemented. Please use the official BIOS for best experience."),
	    QMessageBox::Ok, this, Qt::Sheet);
	fail->setAttribute(Qt::WA_DeleteOnClose);
	fail->show();
}

void Window::reloadDisplayDriver() {
	if (m_controller && m_display) {
		m_display->stopDrawing();
	}
#ifdef ENABLE_SCRIPTING
	if (m_scripting) {
		m_scripting->setVideoBackend(nullptr);
	}
#endif
	std::shared_ptr<VideoProxy> proxy;
	if (m_display) {
		proxy = m_display->videoProxy();
	}
	m_display = std::unique_ptr<QGBA::Display>(Display::create(m_playerView->screen()));
	if (!m_display) {
		LOG(QT, ERROR) << tr("Failed to create an appropriate display device, falling back to software display. "
		                     "Games may run slowly, especially with larger windows.");
		Display::setDriver(Display::Driver::QT);
		m_display = std::unique_ptr<Display>(Display::create(m_playerView->screen()));
	}
	m_playerView->setDisplay(m_display.get());
	m_display->setControllerOverlayEnabled(isFullScreen());
#if defined(BUILD_GL) || defined(BUILD_GLES2)
	m_shaderView.reset();
	if (m_display->supportsShaders()) {
		m_shaderView = std::make_unique<ShaderSelector>(m_display.get(), m_config);
		emit shaderSelectorAdded(m_shaderView.get());
	} else {
		emit shaderSelectorAdded(nullptr);
	}
#endif

	m_display->setAIObjective(m_aiObjective);
	connect(m_display.get(), &QGBA::Display::hideCursor, [this]() {
		if (isFullScreen() && centralWidget() == m_playerView) {
			m_display->setCursor(Qt::BlankCursor);
		}
	});
	connect(m_display.get(), &QGBA::Display::showCursor, [this]() { m_display->unsetCursor(); });

	connect(m_display.get(), &QGBA::Display::contentSizeChanged, [this](const QSize& size) {
		if (centralWidget() == m_playerView && !size.isEmpty() && m_frameScale > 0 &&
		    !m_config->getOption("lockFrameSize").toInt()) {
			resizeFrame(size * m_frameScale);
		}
	});

	m_display->configure(m_config);
#if defined(BUILD_GL) || defined(BUILD_GLES2)
	if (m_shaderView) {
		m_shaderView->refreshShaders();
	}
#endif

	if (m_controller) {
		attachDisplay();
	}
	m_display->show();
#ifdef M_CORE_GB
	m_display->setMinimumSize(GB_VIDEO_HORIZONTAL_PIXELS, GB_VIDEO_VERTICAL_PIXELS);
#elif defined(M_CORE_GBA)
	m_display->setMinimumSize(GBA_VIDEO_HORIZONTAL_PIXELS, GBA_VIDEO_VERTICAL_PIXELS);
#endif

	QString backgroundImage = m_config->getOption("backgroundImage");
	if (backgroundImage.isEmpty()) {
		m_display->setBackgroundImage(QImage{});
	} else {
		m_display->setBackgroundImage(QImage{backgroundImage});
	}

	if (!proxy) {
		proxy = std::make_shared<VideoProxy>();
	}
	m_display->setVideoProxy(std::move(proxy));
#ifdef ENABLE_SCRIPTING
	if (m_scripting) {
		m_scripting->setVideoBackend(m_display->videoBackend());
	}
#endif
}

void Window::reloadAudioDriver() {
	if (!m_controller) {
		return;
	}
	if (m_audioProcessor) {
		m_audioProcessor->stop();
		m_audioProcessor.reset();
	}

	m_audioProcessor = std::unique_ptr<AudioProcessor>(AudioProcessor::create());
	m_audioProcessor->setInput(m_controller);
	m_audioProcessor->configure(m_config);
	if (!m_audioProcessor->start()) {
		LOG(QT, WARN) << tr("Failed to start audio processor");
		m_audioProcessor = std::make_unique<AudioProcessorDummy>();
		m_audioProcessor->setInput(m_controller);
		m_audioProcessor->configure(m_config);
	}
}

void Window::changeRenderer() {
	if (!m_controller) {
		return;
	}

	CoreController::Interrupter interrupter(m_controller);
	// The GPU renderer serves human play. AI control needs the software renderer,
	// whose finished frame lines up with the captured game state (atomic:true).
	if (m_config->getOption("hwaccelVideo").toInt() && !m_controller->aiControl() && m_display->supportsShaders() &&
	    m_controller->supportsFeature(CoreController::Feature::OPENGL)) {
		m_display->videoProxy()->attach(m_controller.get());

		int fb = m_display->framebufferHandle();
		if (fb >= 0) {
			m_controller->setFramebufferHandle(fb);
			m_config->updateOption("videoScale");
		}
	} else {
		m_display->videoProxy()->detach(m_controller.get());
		m_controller->setFramebufferHandle(-1);
	}
}

void Window::tryMakePortable() {
	QMessageBox* confirm = new QMessageBox(QMessageBox::Question, tr("Really make portable?"),
	                                       tr("This will make the emulator load its configuration from the same directory as the executable. Do you want to continue?"),
	                                       QMessageBox::Yes | QMessageBox::Cancel, this, Qt::Sheet);
	confirm->setAttribute(Qt::WA_DeleteOnClose);
	connect(confirm->button(QMessageBox::Yes), &QAbstractButton::clicked, m_config, &ConfigController::makePortable);
	confirm->show();
}

void Window::mustRestart() {
	if (m_mustRestart.isActive()) {
		return;
	}
	m_mustRestart.start();
	QMessageBox* dialog = new QMessageBox(QMessageBox::Warning, tr("Restart needed"),
	                                      tr("Some changes will not take effect until the emulator is restarted."),
	                                      QMessageBox::Ok, this, Qt::Sheet);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->show();
}

void Window::mustReset() {
	if (m_mustReset.isActive() || !m_controller) {
		return;
	}
	m_mustReset.start();
	QMessageBox* dialog = new QMessageBox(QMessageBox::Warning, tr("Reset needed"),
	                                      tr("Some changes will not take effect until the game is reset."),
	                                      QMessageBox::Ok, this, Qt::Sheet);
	dialog->setAttribute(Qt::WA_DeleteOnClose);
	dialog->show();
}

void Window::recordFrame() {
	m_frameList.append(m_frameTimer.nsecsElapsed());
	m_frameTimer.restart();
}

void Window::showFPS() {
	qint64 total = 0;
	for (qint64 t : m_frameList) {
		total += t;
	}
	if (!total) {
		updateTitle();
		return;
	}
	double fps = (m_frameList.size() * 1e10) / total;
	m_frameList.clear();
	fps = round(fps) / 10.f;
	updateTitle(fps);
}

void Window::updateTitle(float fps) {
	QString title;
	if (m_config->getOption("dynamicTitle", 1).toInt() && m_controller) {
		QString filePath = windowFilePath();
		if (m_config->getOption("showFilename").toInt() && !filePath.isNull()) {
			QFileInfo fileInfo(filePath);
			title = fileInfo.fileName();
		} else {
			title = m_controller->title();
		}

		MultiplayerController* multiplayer = m_controller->multiplayerController();
		if (multiplayer && multiplayer->attached() > 1) {
			title += tr(" -  Player %1 of %2").arg(m_playerId + 1).arg(multiplayer->attached());
			for (auto& action : m_nonMpActions) {
				action->setEnabled(false);
			}
		} else {
			for (auto& action : m_nonMpActions) {
				action->setEnabled(true);
			}
		}
	}
	if (title.isNull()) {
		setWindowTitle(tr("%1 - %2").arg(projectName).arg(projectVersion));
	} else if (fps < 0) {
		setWindowTitle(tr("%1 - %2 - %3").arg(projectName).arg(title).arg(projectVersion));
	} else {
		setWindowTitle(tr("%1 - %2 (%3 fps) - %4").arg(projectName).arg(title).arg(fps).arg(projectVersion));
	}
}

void Window::openStateWindow(LoadSave ls) {
	if (m_stateWindow) {
		return;
	}
	MultiplayerController* multiplayer = m_controller->multiplayerController();
	if (multiplayer && multiplayer->attached() > 1) {
		return;
	}
	bool wasPaused = m_controller->isPaused();
	m_stateWindow = new LoadSaveState(m_controller);
	connect(this, &Window::shutdown, m_stateWindow, &QWidget::close);
	connect(m_stateWindow, &LoadSaveState::closed, [this]() {
		attachWidget(m_playerView);
		m_stateWindow = nullptr;
		QMetaObject::invokeMethod(this, "setFocus", Qt::QueuedConnection);
	});
	if (!wasPaused) {
		m_controller->setPaused(true);
		connect(m_stateWindow, &LoadSaveState::closed, [this]() {
			if (m_controller) {
				m_controller->setPaused(false);
			}
		});
	}
	m_stateWindow->setAttribute(Qt::WA_DeleteOnClose);
	m_stateWindow->setMode(ls);

	m_stateWindow->setDimensions(contentSize(true));
	m_config->updateOption("lockAspectRatio");
	m_config->updateOption("lockIntegerScaling");

	QImage still(m_controller->getPixels());
	if (still.format() != QImage::Format_RGB888) {
		still = still.convertToFormat(QImage::Format_RGB888);
	}
	if (still.height() > 512 || still.width() > 512) {
		still = still.scaled(384, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGB888);
	}
	QImage output(still.size(), QImage::Format_RGB888);
	size_t dims[] = {7, 7};
	struct ConvolutionKernel kern;
	ConvolutionKernelCreate(&kern, 2, dims);
	ConvolutionKernelFillRadial(&kern, true);
	Convolve2DClampChannels8(still.constBits(), output.bits(), still.width(), still.height(), still.bytesPerLine(), 3, &kern);
	ConvolutionKernelDestroy(&kern);

	QPixmap pixmap;
	pixmap.convertFromImage(output);
	m_stateWindow->setBackground(pixmap);

#ifndef Q_OS_MAC
	showMenu(true);
#endif
	attachWidget(m_stateWindow);
}

void Window::showMobilePairing() {
	if (!m_mobilePairing) {
		m_mobilePairing = new MobilePairing(this);
		connect(this, &Window::shutdown, m_mobilePairing, &MobilePairing::stop);
	}
	m_mobilePairing->open();
}

void Window::setupMenu(QMenuBar* menubar) {
	installEventFilter(m_shortcutController);

	menubar->clear();
	m_actions.addMenu(tr("&File"), "file");

	m_actions.addAction(tr("Load &ROM..."), "loadROM", this, &Window::selectROM, "file", QKeySequence::Open);
	m_actions.addAction(tr("Choose ROM folder..."), "chooseROMFolder", m_gameLibrary, &GameLibrary::chooseFolder,
	                    "file");
#ifdef USE_SQLITE3
	m_actions.addAction(
	    tr("Classic library"), "classicLibrary",
	    [this]() {
		    if (!m_controller) {
			    attachWidget(m_libraryView);
		    }
	    },
	    "file");
#endif
	m_actions.addAction(
	    tr("Return to game library"), "gameLibrary",
	    [this]() {
		    if (m_controller) {
			    m_controller->stop();
		    } else {
			    detachWidget();
		    }
	    },
	    "file");

#ifdef USE_SQLITE3
	m_actions.addAction(tr("Load ROM in archive..."), "loadROMInArchive", this, &Window::selectROMInArchive, "file");
	m_actions.addAction(tr("Add folder to classic library..."), "addDirToLibrary", this, &Window::addDirToLibrary,
	                    "file");
#endif

	m_actions.addMenu(tr("Save games"), "saves", "file");
	addGameAction(tr("Load alternate save game..."), "loadAlternateSave", [this]() {
		this->selectSave(false);
	}, "saves");
	addGameAction(tr("Load temporary save game..."), "loadTemporarySave", [this]() {
		this->selectSave(true);
	}, "saves");

	m_actions.addSeparator("saves");

	m_actions.addAction(tr("Convert save game..."), "convertSave", openTView<SaveConverter>(), "saves");

#ifdef M_CORE_GBA
	auto importShark = addGameAction(tr("Import GameShark Save..."), "importShark", this, &Window::importSharkport, "saves");
	m_platformActions.insert(mPLATFORM_GBA, importShark);

	auto exportShark = addGameAction(tr("Export GameShark Save..."), "exportShark", this, &Window::exportSharkport, "saves");
	m_platformActions.insert(mPLATFORM_GBA, exportShark);
#endif

	m_actions.addSeparator("saves");
	std::shared_ptr<Action> savePlayerAction;
	ConfigOption* savePlayer = m_config->addOption("savePlayerId");
	savePlayerAction = savePlayer->addValue(tr("Automatically determine"), 0, &m_actions, "saves");
	m_nonMpActions.append(savePlayerAction);

	for (int i = 1; i < 5; ++i) {
		savePlayerAction = savePlayer->addValue(tr("Use player %0 save game").arg(i), i, &m_actions, "saves");
		m_nonMpActions.append(savePlayerAction);
	}
	savePlayer->connect([this](const QVariant& value) {
		if (m_controller) {
			m_controller->changePlayer(value.toInt());
		}
	}, this);
	m_config->updateOption("savePlayerId");

	m_actions.addAction(tr("Load &patch..."), "loadPatch", this, &Window::selectPatch, "file");

#ifdef M_CORE_GBA
	m_actions.addAction(tr("Boot BIOS"), "bootBIOS", this, &Window::bootBIOS, "file");
#endif

#ifdef M_CORE_GBA
	auto scanCard = addGameAction(tr("Scan e-Reader dotcodes..."), "scanCard", this, &Window::scanCard, "file");
	m_platformActions.insert(mPLATFORM_GBA, scanCard);
#endif

	addGameAction(tr("ROM &info..."), "romInfo", openControllerTView<ROMInfo>(), "file");

	m_actions.addMenu(tr("Recent"), "mru", "file");
	m_actions.addSeparator("file");

	auto loadState = addGameAction(tr("&Load state"), "loadState", [this]() {
		this->openStateWindow(LoadSave::LOAD);
	}, "file", QKeySequence("F10"));
	m_nonMpActions.append(loadState);

	auto loadStateFile = addGameAction(tr("Load state file..."), "loadStateFile", [this]() {
		this->selectState(true);
	}, "file");
	m_nonMpActions.append(loadStateFile);

	auto saveState = addGameAction(tr("&Save state"), "saveState", [this]() {
		this->openStateWindow(LoadSave::SAVE);
	}, "file", QKeySequence("Shift+F10"));
	m_nonMpActions.append(saveState);

	auto saveStateFile = addGameAction(tr("Save state file..."), "saveStateFile", [this]() {
		this->selectState(false);
	}, "file");
	m_nonMpActions.append(saveStateFile);

	m_actions.addMenu(tr("Quick load"), "quickLoad", "file");
	m_actions.addMenu(tr("Quick save"), "quickSave", "file");

	auto quickLoad = addGameAction(tr("Load recent"), "quickLoad", [this] {
		m_controller->loadState();
	}, "quickLoad");
	m_nonMpActions.append(quickLoad);

	auto quickSave = addGameAction(tr("Save recent"), "quickSave", [this] {
		m_controller->saveState();
	}, "quickSave");
	m_nonMpActions.append(quickSave);

	m_actions.addSeparator("quickLoad");
	m_actions.addSeparator("quickSave");

	auto undoLoadState = addGameAction(tr("Undo load state"), "undoLoadState", &CoreController::loadBackupState, "quickLoad", QKeySequence("F11"));
	m_nonMpActions.append(undoLoadState);

	auto undoSaveState = addGameAction(tr("Undo save state"), "undoSaveState", &CoreController::saveBackupState, "quickSave", QKeySequence("Shift+F11"));
	m_nonMpActions.append(undoSaveState);

	m_actions.addSeparator("quickLoad");
	m_actions.addSeparator("quickSave");

	for (int i = 1; i < 10; ++i) {
		auto quickLoad = addGameAction(tr("State &%1").arg(i),  QString("quickLoad.%1").arg(i), [this, i]() {
			m_controller->loadState(i);
		}, "quickLoad", QString("F%1").arg(i));
		m_nonMpActions.append(quickLoad);

		auto quickSave = addGameAction(tr("State &%1").arg(i),  QString("quickSave.%1").arg(i), [this, i]() {
			m_controller->saveState(i);
		}, "quickSave", QString("Shift+F%1").arg(i));
		m_nonMpActions.append(quickSave);
	}

	m_actions.addSeparator("file");
	m_multiWindow = m_actions.addAction(tr("New multiplayer window"), "multiWindow", GBAApp::app(), &GBAApp::newWindow, "file");

#ifdef M_CORE_GBA
	auto dolphin = m_actions.addAction(tr("Connect to Dolphin..."), "connectDolphin", openNamedTView<DolphinConnector>(&m_dolphinView, true, this), "file");
	m_platformActions.insert(mPLATFORM_GBA, dolphin);
#endif

	m_actions.addSeparator("file");

	m_actions.addAction(tr("Report bug..."), "bugReport", openTView<ReportView>(), "file");

#ifndef Q_OS_MAC
	m_actions.addSeparator("file");
#endif

	m_actions.addAction(tr("About..."), "about", openTView<AboutScreen>(), "file")->setRole(Action::Role::ABOUT);
	m_actions.addAction(tr("E&xit"), "quit", this, &Window::quitFromTray, "file", QKeySequence::Quit)
	    ->setRole(Action::Role::QUIT);

	m_actions.addMenu(tr("&Emulation"), "emu");
	addGameAction(tr("&Reset"), "reset", &CoreController::reset, "emu", QKeySequence("Ctrl+R"));
	addGameAction(tr("Sh&utdown"), "shutdown", &CoreController::stop, "emu");
	m_actions.addSeparator("emu");

	addGameAction(tr("Replace ROM..."), "replaceROM", this, &Window::replaceROM, "emu");
	addGameAction(tr("Yank game pak"), "yank", &CoreController::yankPak, "emu");
	m_actions.addSeparator("emu");

	auto pause = m_actions.addBooleanAction(tr("&Pause"), "pause", [this](bool paused) {
		if (m_controller) {
			m_controller->setPaused(paused);
		} else {
			m_pendingPause = paused;
		}
	}, "emu", QKeySequence("Ctrl+P"));
	connect(this, &Window::paused, pause.get(), &Action::setActive);

	addGameAction(tr("&Next frame"), "frameAdvance", &CoreController::frameAdvance, "emu", QKeySequence("Ctrl+N"));

	m_actions.addSeparator("emu");

	m_actions.addHeldAction(tr("Fast forward (held)"), "holdFastForward", [this](bool held) {
		if (m_controller) {
			m_controller->setFastForward(held);
		}
	}, "emu", QKeySequence(Qt::Key_Tab));

	addGameAction(tr("&Fast forward"), "fastForward", [this](bool value) {
		m_controller->forceFastForward(value);
	}, "emu", QKeySequence("Shift+Tab"));

	m_actions.addMenu(tr("Fast forward speed"), "fastForwardSpeed", "emu");
	ConfigOption* ffspeed = m_config->addOption("fastForwardRatio");
	ffspeed->connect([this](const QVariant&) {
		reloadConfig();
	}, this);
	ffspeed->addValue(tr("Unbounded"), -1.0f, &m_actions, "fastForwardSpeed");
	ffspeed->setValue(QVariant(-1.0f));
	m_actions.addSeparator("fastForwardSpeed");
	for (int i = 2; i < 11; ++i) {
		ffspeed->addValue(tr("%0x").arg(i), i, &m_actions, "fastForwardSpeed");
	}
	m_config->updateOption("fastForwardRatio");

	addGameAction(tr("Increase fast forward speed"), "fastForwardUp", [this] {
		float newRatio = m_config->getOption("fastForwardRatio", 1.0f).toFloat() + 1.0f;
		if (newRatio >= 3.0f) {
			m_config->setOption("fastForwardRatio", QVariant(newRatio));
		}
	}, "emu");

	addGameAction(tr("Decrease fast forward speed"), "fastForwardDown", [this] {
		float newRatio = m_config->getOption("fastForwardRatio").toFloat() - 1.0f;
		if (newRatio >= 2.0f) {
			m_config->setOption("fastForwardRatio", QVariant(newRatio));
		}
	}, "emu");

	auto rewindHeld = m_actions.addHeldAction(tr("Rewind (held)"), "holdRewind", [this](bool held) {
		// Prevent rewinding while the load/save state window is active
		if (held && this->m_stateWindow != nullptr) {
			return;
		}

		if (m_controller) {
			m_controller->setRewinding(held);
		}
	}, "emu", QKeySequence("`"));
	m_nonMpActions.append(rewindHeld);

	auto rewind = addGameAction(tr("Re&wind"), "rewind", [this]() {
		m_controller->rewind();
	}, "emu", QKeySequence("~"));
	m_nonMpActions.append(rewind);

	auto frameRewind = addGameAction(tr("Step backwards"), "frameRewind", [this] () {
		m_controller->rewind(1);
	}, "emu", QKeySequence("Ctrl+B"));
	m_nonMpActions.append(frameRewind);

	m_actions.addSeparator("emu");

	m_actions.addMenu(tr("Solar sensor"), "solar", "emu");
	m_actions.addAction(tr("Increase solar level"), "increaseLuminanceLevel", &m_inputController, &InputController::increaseLuminanceLevel, "solar");
	m_actions.addAction(tr("Decrease solar level"), "decreaseLuminanceLevel", &m_inputController, &InputController::decreaseLuminanceLevel, "solar");
	m_actions.addAction(tr("Brightest solar level"), "maxLuminanceLevel", [this]() {
		m_inputController.setLuminanceLevel(10);
	}, "solar");
	m_actions.addAction(tr("Darkest solar level"), "minLuminanceLevel", [this]() {
		m_inputController.setLuminanceLevel(0);
	}, "solar");

	m_actions.addSeparator("solar");
	for (int i = 0; i <= 10; ++i) {
		m_actions.addAction(tr("Brightness %1").arg(QString::number(i)), QString("luminanceLevel.%1").arg(QString::number(i)), [this, i]() {
			m_inputController.setLuminanceLevel(i);
		}, "solar");
	}

#ifdef M_CORE_GB
	m_actions.addAction(tr("Load camera image..."), "loadCamImage", this, &Window::loadCamImage, "emu");

	auto gbPrint = addGameAction(tr("Game Boy Printer..."), "gbPrint", [this]() {
		PrinterView* view = new PrinterView(m_controller);
		openView(view);
		m_controller->attachPrinter();
	}, "emu");
	m_platformActions.insert(mPLATFORM_GB, gbPrint);
#endif

#ifdef M_CORE_GBA
	auto bcGate = addGameAction(tr("BattleChip Gate..."), "bcGate", openControllerTView<BattleChipView>(this), "emu");
	m_platformActions.insert(mPLATFORM_GBA, bcGate);
#endif

	m_actions.addMenu(tr("Audio/&Video"), "av");
	m_actions.addMenu(tr("Frame size"), "frame", "av");
	for (int i = 1; i <= 8; ++i) {
		auto setSize =
		    m_actions.addAction(tr("%1×").arg(QString::number(i)), QString("frame.%1x").arg(QString::number(i)),
			                    std::bind(&Window::setFrameSize, this, i), "frame");
		setSize->setExclusive(true);
		if (m_frameScale == i) {
			QSignalBlocker blocker(setSize.get());
			setSize->setActive(true);
		}
		m_frameSizes[i] = setSize;
	}
	QKeySequence fullscreenKeys;
#ifdef Q_OS_WIN
	fullscreenKeys = QKeySequence("Alt+Return");
#else
	fullscreenKeys = QKeySequence("Ctrl+F");
#endif
	m_actions.addSeparator("frame");
	m_actions.addAction(tr("Toggle fullscreen"), "fullscreen", this, &Window::toggleFullScreen, "frame", fullscreenKeys);

	ConfigOption* lockFrameSize = m_config->addOption("lockFrameSize");
	lockFrameSize->addBoolean(tr("&Lock frame size"), &m_actions, "frame");
	lockFrameSize->connect([this](const QVariant& value) {
		if (m_display) {
			if (value.toBool()) {
				if (m_frameScale > 0) {
					m_display->setMaximumScale(m_frameScale);
				} else {
					m_frameSize = m_display->size();
					m_config->setOption("frameWidth", m_frameSize.width());
					m_config->setOption("frameHeight", m_frameSize.height());
					m_display->setMaximumSize(m_frameSize);
				}
			} else {
				m_display->setMaximumSize({});
				resizeEvent(nullptr);
			}
		}
	}, this);
	m_config->updateOption("lockFrameSize");

	ConfigOption* lockAspectRatio = m_config->addOption("lockAspectRatio");
	lockAspectRatio->addBoolean(tr("Lock aspect ratio"), &m_actions, "av");
	lockAspectRatio->connect([this](const QVariant& value) {
		if (m_display) {
			m_display->lockAspectRatio(value.toBool());
		}
		if (m_stateWindow) {
			m_stateWindow->setLockAspectRatio(value.toBool());
		}
	}, this);
	m_config->updateOption("lockAspectRatio");

	ConfigOption* lockIntegerScaling = m_config->addOption("lockIntegerScaling");
	lockIntegerScaling->addBoolean(tr("Force integer scaling"), &m_actions, "av");
	lockIntegerScaling->connect([this](const QVariant& value) {
		if (m_display) {
			m_display->lockIntegerScaling(value.toBool());
		}
		if (m_stateWindow) {
			m_stateWindow->setLockIntegerScaling(value.toBool());
		}
	}, this);
	m_config->updateOption("lockIntegerScaling");

	ConfigOption* interframeBlending = m_config->addOption("interframeBlending");
	interframeBlending->addBoolean(tr("Interframe blending"), &m_actions, "av");
	interframeBlending->connect([this](const QVariant& value) {
		if (m_display) {
			m_display->interframeBlending(value.toBool());
		}
	}, this);
	m_config->updateOption("interframeBlending");

	ConfigOption* resampleVideo = m_config->addOption("resampleVideo");
	resampleVideo->addBoolean(tr("Bilinear filtering"), &m_actions, "av");
	resampleVideo->connect([this](const QVariant& value) {
		if (m_display) {
			m_display->filter(value.toBool());
		}
	}, this);
	m_config->updateOption("resampleVideo");

	m_actions.addMenu(tr("Frame&skip"),"skip", "av");
	ConfigOption* skip = m_config->addOption("frameskip");
	skip->connect([this](const QVariant&) {
		reloadConfig();
	}, this);
	for (int i = 0; i <= 10; ++i) {
		skip->addValue(QString::number(i), i, &m_actions, "skip");
	}
	m_config->updateOption("frameskip");

	m_actions.addSeparator("av");

	ConfigOption* mute = m_config->addOption("mute");
	auto muteAction = mute->addBoolean(tr("Mute"), &m_actions, "av");
	muteAction->setActive(m_config->getOption("mute").toInt());
	mute->connect([this](const QVariant& value) {
		m_config->setOption("fastForwardMute", static_cast<bool>(value.toInt()));
		reloadConfig();
	}, this);

	m_actions.addMenu(tr("FPS target"),"target", "av");
	ConfigOption* fpsTargetOption = m_config->addOption("fpsTarget");
	QMap<double, std::shared_ptr<Action>> fpsTargets;
	for (int fps : {15, 30, 45, 60, 90, 120, 240}) {
		fpsTargets[fps] = fpsTargetOption->addValue(QString::number(fps), fps, &m_actions, "target");
	}
	m_actions.addSeparator("target");
	double nativeGB = double(GBA_ARM7TDMI_FREQUENCY) / double(VIDEO_TOTAL_LENGTH);
	fpsTargets[nativeGB] = fpsTargetOption->addValue(tr("Native (59.7275)"), nativeGB, &m_actions, "target");

	fpsTargetOption->connect([this, fpsTargets = std::move(fpsTargets)](const QVariant& value) {
		reloadConfig();
		for (auto iter = fpsTargets.begin(); iter != fpsTargets.end(); ++iter) {
			bool enableSignals = iter.value()->blockSignals(true);
			iter.value()->setActive(abs(iter.key() - value.toDouble()) < 0.001);
			iter.value()->blockSignals(enableSignals);
		}
	}, this);
	m_config->updateOption("fpsTarget");

	m_actions.addSeparator("av");

#ifdef USE_PNG
	addGameAction(tr("Take &screenshot"), "screenshot", [this]() {
		m_controller->screenshot();
	}, "av", tr("F12"));
#endif

#ifdef USE_FFMPEG
	addGameAction(tr("Record A/V..."), "recordOutput", openNamedControllerTView<VideoView>(&m_videoView, true), "av");
	addGameAction(tr("Record GIF/WebP/APNG..."), "recordGIF", openNamedControllerTView<GIFView>(&m_gifView, true), "av");
#endif

	m_actions.addSeparator("av");
	m_actions.addMenu(tr("Video layers"), "videoLayers", "av");
	m_actions.addMenu(tr("Audio channels"), "audioChannels", "av");

	addGameAction(tr("Adjust layer placement..."), "placementControl", openControllerTView<PlacementControl>(), "av");

#ifndef Q_OS_MAC
	m_actions.addSeparator("av");
	m_actions.addBooleanAction(tr("Hide &menu"), "hideMenu", [this](bool hidden) {
		showMenu(!hidden);
	}, "av", QKeySequence("Ctrl+M"));
#endif

	m_actions.addMenu(tr("&Tools"), "tools");
	m_actions.addAction(tr("Pair iPhone…"), "pairMobile", this, &Window::showMobilePairing, "tools");
	m_actions.addAction(tr("View &logs..."), "viewLogs", static_cast<QWidget*>(m_logView), &QWidget::show, "tools");

	m_actions.addAction(tr("Game &overrides..."), "overrideWindow", [this]() {
		if (!m_overrideView) {
			m_overrideView = new OverrideView(m_config);
			if (m_controller) {
				m_overrideView->setController(m_controller);
			}
			connect(this, &Window::shutdown, m_overrideView.data(), &QWidget::close);
		}
		m_overrideView->show();
		m_overrideView->activateWindow();
		m_overrideView->raise();
	}, "tools");

	m_actions.addAction(tr("Game Pak sensors..."), "sensorWindow", [this]() {
		if (!m_sensorView) {
			m_sensorView = new SensorView(&m_inputController);
			if (m_controller) {
				m_sensorView->setController(m_controller);
			}
			connect(this, &Window::shutdown, m_sensorView.data(), &QWidget::close);
		}
		m_sensorView->show();
		m_sensorView->activateWindow();
		m_sensorView->raise();
	}, "tools");

	addGameAction(tr("&Cheats..."), "cheatsWindow", openControllerTView<CheatsView>(), "tools");
#ifdef ENABLE_SCRIPTING
	m_actions.addAction(tr("Scripting..."), "scripting", this, &Window::scriptingOpen, "tools");
#endif

	m_actions.addAction(tr("Create forwarder..."), "createForwarder", openTView<ForwarderView>(), "tools");

	m_actions.addSeparator("tools");
	m_actions.addAction(tr("Settings..."), "settings", this, &Window::openSettingsWindow, "tools")->setRole(Action::Role::SETTINGS);
	m_actions.addAction(tr("Make portable"), "makePortable", this, &Window::tryMakePortable, "tools");

	m_actions.addSeparator("tools");
#ifdef ENABLE_DEBUGGERS
	m_actions.addAction(tr("Open debugger console..."), "debuggerWindow", this, &Window::consoleOpen, "tools");
#ifdef ENABLE_GDB_STUB
	auto gdbWindow = addGameAction(tr("Start &GDB server..."), "gdbWindow", this, &Window::gdbOpen, "tools");
	m_platformActions.insert(mPLATFORM_GBA, gdbWindow);
#endif
#endif
#if defined(ENABLE_DEBUGGERS) || defined(ENABLE_SCRIPTING)
	m_actions.addSeparator("tools");
#endif

	m_actions.addMenu(tr("Game state views"), "stateViews", "tools");
	addGameAction(tr("View &palette..."), "paletteWindow", openControllerTView<PaletteView>(), "stateViews");
	addGameAction(tr("View &sprites..."), "spriteWindow", openControllerTView<ObjView>(), "stateViews");
	addGameAction(tr("View &tiles..."), "tileWindow", openControllerTView<TileView>(), "stateViews");
	addGameAction(tr("View &map..."), "mapWindow", openControllerTView<MapView>(), "stateViews");
	addGameAction(tr("&Frame inspector..."), "frameWindow", openNamedControllerTView<FrameView>(&m_frameView, false), "stateViews");
	addGameAction(tr("View memory..."), "memoryView", openControllerTView<MemoryView>(), "stateViews");
	addGameAction(tr("Search memory..."), "memorySearch", openControllerTView<MemorySearch>(), "stateViews");
	addGameAction(tr("View &I/O registers..."), "ioViewer", openControllerTView<IOViewer>(), "stateViews");

#ifdef ENABLE_DEBUGGERS
	addGameAction(tr("Log memory &accesses..."), "memoryAccessView", [this]() {
		std::weak_ptr<MemoryAccessLogController> controller = m_controller->memoryAccessLogController();
		MemoryAccessLogView* view = new MemoryAccessLogView(controller);
		connect(m_controller.get(), &CoreController::stopping, view, &QWidget::close);
		openView(view);
	}, "tools");
#endif

#if defined(USE_FFMPEG) && defined(M_CORE_GBA)
	m_actions.addSeparator("tools");
	m_actions.addAction(tr("Convert e-Reader card image to raw..."), "parseCard", this, &Window::parseCard, "tools");
#endif

	m_actions.addSeparator("tools");
	addGameAction(tr("Record debug video log..."), "recordVL", this, &Window::startVideoLog, "tools");
	addGameAction(tr("Stop debug video log"), "stopVL", [this]() {
		m_controller->endVideoLog();
	}, "tools");

	m_actions.addHiddenAction(tr("Exit fullscreen"), "exitFullScreen", this, &Window::exitFullScreen, "frame", QKeySequence("Esc"));

	m_actions.addHeldAction(tr("GameShark Button (held)"), "holdGSButton", [this](bool held) {
		if (m_controller) {
			mCheatPressButton(m_controller->cheatDevice(), held);
		}
	}, "tools");

	m_actions.addHiddenMenu(tr("Autofire"), "autofire");
	m_actions.addHeldAction(tr("Autofire A"), "autofireA", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_A, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire B"), "autofireB", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_B, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire L"), "autofireL", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_L, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire R"), "autofireR", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_R, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire Start"), "autofireStart", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_START, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire Select"), "autofireSelect", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_SELECT, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire Up"), "autofireUp", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_UP, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire Right"), "autofireRight", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_RIGHT, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire Down"), "autofireDown", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_DOWN, held);
		}
	}, "autofire");
	m_actions.addHeldAction(tr("Autofire Left"), "autofireLeft", [this](bool held) {
		if (m_controller) {
			m_controller->setAutofire(GBA_KEY_LEFT, held);
		}
	}, "autofire");

	for (auto& action : m_gameActions) {
		action->setEnabled(false);
	}

	new AIController(this, &m_actions);
	m_shortcutController->rebuildItems();
	m_actions.rebuildMenu(menuBar(), this, *m_shortcutController);
}

void Window::setupOptions() {
	ConfigOption* videoSync = m_config->addOption("videoSync");
	videoSync->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* audioSync = m_config->addOption("audioSync");
	audioSync->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* skipBios = m_config->addOption("skipBios");
	skipBios->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* useBios = m_config->addOption("useBios");
	useBios->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* buffers = m_config->addOption("audioBuffers");
	buffers->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* sampleRate = m_config->addOption("sampleRate");
	sampleRate->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* volume = m_config->addOption("volume");
	volume->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* volumeFf = m_config->addOption("fastForwardVolume");
	volumeFf->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* muteFf = m_config->addOption("fastForwardMute");
	muteFf->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* rewindEnable = m_config->addOption("rewindEnable");
	rewindEnable->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* rewindBufferCapacity = m_config->addOption("rewindBufferCapacity");
	rewindBufferCapacity->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* rewindBufferInterval = m_config->addOption("rewindBufferInterval");
	rewindBufferInterval->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* allowOpposingDirections = m_config->addOption("allowOpposingDirections");
	allowOpposingDirections->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* saveStateExtdata = m_config->addOption("saveStateExtdata");
	saveStateExtdata->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* loadStateExtdata = m_config->addOption("loadStateExtdata");
	loadStateExtdata->connect([this](const QVariant&) {
		reloadConfig();
	}, this);

	ConfigOption* preload = m_config->addOption("preload");
	preload->connect([this](const QVariant& value) {
		m_manager->setPreload(value.toBool());
	}, this);
	m_config->updateOption("preload");

	ConfigOption* showFps = m_config->addOption("showFps");
	showFps->connect([this](const QVariant& value) {
		if (!value.toInt()) {
			m_fpsTimer.stop();
			updateTitle();
		} else if (m_controller) {
			m_fpsTimer.start();
			m_frameTimer.start();
		}
	}, this);

	ConfigOption* showOSD = m_config->addOption("showOSD");
	showOSD->connect([this](const QVariant& value) {
		if (m_display && !value.isNull()) {
			m_display->showOSDMessages(value.toBool());
		}
	}, this);

	ConfigOption* showFrameCounter = m_config->addOption("showFrameCounter");
	showFrameCounter->connect([this](const QVariant& value) {
		if (m_display) {
			m_display->showFrameCounter(value.toBool());
		}
	}, this);

	ConfigOption* showResetInfo = m_config->addOption("showResetInfo");
	showResetInfo->connect([this](const QVariant& value) {
		if (m_controller) {
			m_controller->showResetInfo(value.toBool());
		}
	}, this);

	ConfigOption* videoScale = m_config->addOption("videoScale");
	videoScale->connect([this](const QVariant& value) {
		if (m_display) {
			m_display->setVideoScale(value.toInt());
#ifdef ENABLE_SCRIPTING
			if (m_controller && m_scripting) {
				m_scripting->updateVideoScale();
			}
#endif
		}
	}, this);

	ConfigOption* dynamicTitle = m_config->addOption("dynamicTitle");
	dynamicTitle->connect([this](const QVariant&) {
		updateTitle();
	}, this);

	ConfigOption* backgroundImage = m_config->addOption("backgroundImage");
	backgroundImage->connect([this](const QVariant& value) {
		if (m_display) {
			QString backgroundImage = value.toString();
			if (backgroundImage.isEmpty()) {
				m_display->setBackgroundImage(QImage{});
			} else {
				m_display->setBackgroundImage(QImage{backgroundImage});
			}
		}
	}, this);
	m_config->updateOption("backgroundImage");
}

void Window::attachWidget(QWidget* widget) {
	if (centralWidget() == widget) {
		return;
	}
	if (centralWidget() == m_gameLibrary && m_wasOpened && !isFullScreen() && !isMaximized()) {
		m_config->setQtOption("gameLibrarySize", m_gameLibrary->size());
	}
	QWidget* previous = takeCentralWidget();
	if (previous) {
		previous->hide();
		if (previous == m_playerView) {
			previous->setParent(this);
		}
	}
	setCentralWidget(widget);
	updatePlayerMode();
	widget->show();
}

void Window::updatePlayerMode() {
	m_playerView->setFullscreen(isFullScreen());
	if (m_display) {
		m_display->setControllerOverlayEnabled(isFullScreen());
		m_display->unsetCursor();
	}
	statusBar()->setVisible(isFullScreen() || centralWidget() != m_playerView);
}

void Window::updateDeckGames() {
	if (!m_controller) {
		m_playerView->setDeckGames({});
		return;
	}
	const auto current = GameLibrary::gameId(m_controller->romFilePath());
	QList<QPair<QString, QString>> games;
	for (const auto& entry : m_gameLibrary->entries()) {
		if (entry.id != current) {
			games.append(qMakePair(entry.id, entry.title));
		}
	}
	m_playerView->setDeckGames(games);
}

void Window::detachWidget() {
	attachWidget(m_gameLibrary);
	QSize librarySize = m_config->getQtOption("gameLibrarySize").toSize();
	resizeFrame(librarySize.isValid() ? librarySize : m_gameLibrary->sizeHint());
	m_gameLibrary->refresh();
}

void Window::appendMRU(const QString& fname) {
	int index = m_mruFiles.indexOf(fname);
	if (index >= 0) {
		m_mruFiles.removeAt(index);
	}
	m_mruFiles.prepend(fname);
	while (m_mruFiles.size() > ConfigController::MRU_LIST_SIZE) {
		m_mruFiles.removeLast();
	}
	updateMRU();
}

void Window::clearMRU() {
	m_mruFiles.clear();
	updateMRU();
}

void Window::updateMRU() {
	m_gameLibrary->setRecentGame(m_mruFiles.value(0));
	m_actions.clearMenu("mru");
	int i = 0;
	for (const QString& file : m_mruFiles) {
		QString displayName(QDir::toNativeSeparators(file).replace("&", "&&"));
		m_actions.addAction(displayName, QString("mru.%1").arg(QString::number(i)), [this, file]() {
			setController(m_manager->loadGame(file));
		}, "mru", QString("Ctrl+%1").arg(i));
		++i;
	}
	m_config->setMRU(m_mruFiles);
	m_config->write();
	m_actions.addSeparator("mru");
	m_actions.addAction(tr("Clear"), "resetMru", this, &Window::clearMRU, "mru");

	m_actions.rebuildMenu(menuBar(), this, *m_shortcutController);
}

void Window::ensureScripting() {
#ifdef ENABLE_SCRIPTING
	if (m_scripting) {
		return;
	}
	m_scripting = std::make_unique<ScriptingController>(m_config);
	m_scripting->setInputController(&m_inputController);
	m_shortcutController->setScriptingController(m_scripting.get());
	if (m_controller) {
		m_scripting->setController(m_controller);
		m_display->installEventFilter(m_scripting.get());
	}

	if (m_display) {
		m_scripting->setVideoBackend(m_display->videoBackend());
	}

	connect(m_scripting.get(), &ScriptingController::autorunScriptsOpened, this, &Window::openView);
#endif
}

std::shared_ptr<Action> Window::addGameAction(const QString& visibleName, const QString& name, Action::Function function, const QString& menu, const QKeySequence& shortcut) {
	auto action = m_actions.addAction(visibleName, name, [this, function = std::move(function)]() {
		if (m_controller) {
			function();
		}
	}, menu, shortcut);
	m_gameActions.append(action);
	return action;
}

template<typename T, typename V>
std::shared_ptr<Action> Window::addGameAction(const QString& visibleName, const QString& name, T* obj, V (T::*method)(), const QString& menu, const QKeySequence& shortcut) {
	return addGameAction(visibleName, name, [obj, method]() {
		(obj->*method)();
	}, menu, shortcut);
}

template<typename V>
std::shared_ptr<Action> Window::addGameAction(const QString& visibleName, const QString& name, V (CoreController::*method)(), const QString& menu, const QKeySequence& shortcut) {
	return addGameAction(visibleName, name, [this, method]() {
		(m_controller.get()->*method)();
	}, menu, shortcut);
}

std::shared_ptr<Action> Window::addGameAction(const QString& visibleName, const QString& name, Action::BooleanFunction function, const QString& menu, const QKeySequence& shortcut) {
	auto action = m_actions.addBooleanAction(visibleName, name, [this, function = std::move(function)](bool value) {
		if (m_controller) {
			function(value);
		}
	}, menu, shortcut);
	m_gameActions.append(action);
	return action;
}

void Window::focusCheck() {
	if (!m_controller) {
		return;
	}
	if (m_config->getOption("pauseOnFocusLost").toInt() && !m_controller->aiControl()) {
		if (QGuiApplication::focusWindow() && m_autoresume) {
			m_controller->setPaused(false);
			m_autoresume = false;
		} else if (!QGuiApplication::focusWindow() && !m_controller->isPaused()) {
			m_autoresume = true;
			m_controller->setPaused(true);
		}
	}
	if (m_config->getOption("muteOnFocusLost").toInt()) {
		if (QGuiApplication::focusWindow()) {
			m_inactiveMute = false;
		} else {
			m_inactiveMute = true;
		}
		updateMute();
	}
}

void Window::updateFrame() {
	if (!m_controller) {
		return;
	}
	QPixmap pixmap;
	pixmap.convertFromImage(m_controller->getPixels());
	m_screenWidget->setPixmap(pixmap);
}

bool Window::switchLibraryGame(const QString& id) {
	const auto path = m_gameLibrary->gamePath(id);
	if (m_pendingClose || path.isEmpty() || !QFileInfo(path).isFile())
		return false;
	auto next = m_manager->loadGame(path);
	if (!next)
		return false;
	setController(next);
	return true;
}

void Window::setController(CoreController* controller) {
	if (!controller) {
		return;
	}
	if (m_pendingClose) {
		return;
	}

	if (m_controller) {
		m_controller->stop();
		QTimer::singleShot(0, this, [this, controller]() {
			setController(controller);
		});
		return;
	}

	QString baseDirectory = controller->baseDirectory();
	QString path = controller->path();
	if (!path.isEmpty()) {
		QString fname;
		if (baseDirectory.isEmpty()) {
			fname = path;
		} else {
			fname = QFileInfo(QDir(baseDirectory), path).filePath();
		}
		if (!fname.isEmpty()) {
			setWindowFilePath(fname);
			appendMRU(fname);
		}
	}

	if (!m_display) {
		reloadDisplayDriver();
	}

	m_controller = std::shared_ptr<CoreController>(controller);
	m_controller->setInputController(&m_inputController);
	m_controller->setLogger(&m_log);

	connect(this, &Window::shutdown, [this]() {
		if (!m_controller) {
			return;
		}
		m_controller->stop();
		disconnect(m_controller.get(), &CoreController::started, this, &Window::gameStarted);
	});

	connect(m_controller.get(), &CoreController::started, this, &Window::gameStarted);
	connect(m_controller.get(), &CoreController::effectiveKeysChanged, m_playerView, &PlayerView::setEffectiveKeys);
	connect(m_controller.get(), &CoreController::started, GBAApp::app(), &GBAApp::suspendScreensaver);
	connect(m_controller.get(), &CoreController::stopping, this, &Window::gameStopped);
	connect(m_controller.get(), &CoreController::aiControlChanged, this, &Window::changeRenderer);
	connect(m_controller.get(), &CoreController::stopping, GBAApp::app(), &GBAApp::resumeScreensaver);
	connect(m_controller.get(), &CoreController::paused, this, &Window::updateFrame);

#ifndef Q_OS_MAC
	connect(m_controller.get(), &CoreController::paused, [this]() {
		showMenu(true);
	});
	connect(m_controller.get(), &CoreController::unpaused, [this]() {
		if(isFullScreen()) {
			showMenu(false);
		}
	});
#endif

	connect(m_controller.get(), &CoreController::paused, GBAApp::app(), &GBAApp::resumeScreensaver);
	connect(m_controller.get(), &CoreController::paused, [this]() {
		emit paused(true);
	});
	connect(m_controller.get(), &CoreController::unpaused, [this]() {
		emit paused(false);
	});
	connect(m_controller.get(), &CoreController::unpaused, GBAApp::app(), &GBAApp::suspendScreensaver);
	connect(m_controller.get(), &CoreController::frameAvailable, this, &Window::recordFrame);
	connect(m_controller.get(), &CoreController::crashed, this, &Window::gameCrashed);
	connect(m_controller.get(), &CoreController::failed, this, &Window::gameFailed);
	connect(m_controller.get(), &CoreController::unimplementedBiosCall, this, &Window::unimplementedBiosCall);

#ifdef M_CORE_GBA
	if (m_controller->platform() == mPLATFORM_GBA) {
		QVariant mb = m_config->takeArgvOption(QString("mb"));
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
		if (mb.canConvert(QMetaType::QString)) {
#else
		if (QMetaType::canConvert(mb.metaType(), QMetaType(QMetaType::QString))) {
#endif
			m_controller->replaceGame(mb.toString());
		}
	}
#endif

#ifdef ENABLE_GDB_STUB
	if (m_gdbController) {
		m_gdbController->setController(m_controller);
	}
#endif

#ifdef ENABLE_DEBUGGERS
	if (m_console) {
		m_console->setController(m_controller);
	}
#endif

#ifdef USE_FFMPEG
	if (m_gifView) {
		m_gifView->setController(m_controller);
	}

	if (m_videoView) {
		m_videoView->setController(m_controller);
	}
#endif

	if (m_sensorView) {
		m_sensorView->setController(m_controller);
	}

	if (m_overrideView) {
		m_overrideView->setController(m_controller);
	}

	if (!m_pendingPatch.isEmpty()) {
		m_controller->loadPatch(m_pendingPatch);
		m_pendingPatch = QString();
	}

#ifdef ENABLE_SCRIPTING
	if (m_scripting) {
		m_scripting->setController(m_controller);

		m_scripting->setVideoBackend(m_display->videoBackend());
	}
#endif

	attachDisplay();
	m_controller->loadConfig(m_config);
	m_config->updateOption("showOSD");
	m_config->updateOption("showFrameCounter");
	m_config->updateOption("showResetInfo");
	m_controller->start();

	if (!m_pendingState.isEmpty()) {
		m_controller->loadState(m_pendingState);
		m_pendingState = QString();
	}

	if (m_pendingPause) {
		m_controller->setPaused(true);
		m_pendingPause = false;
	}

#ifdef ENABLE_SCRIPTING
	if (!m_scripting) {
		QStringList scripts = m_config->getArgvOption("script").toStringList();
		if (!scripts.isEmpty()) {
			scriptingOpen();
			for (const auto& scriptPath : scripts) {
				m_scripting->loadFile(scriptPath);
			}
		}
	}
#endif
}

void Window::attachDisplay() {
	m_display->attach(m_controller);
	connect(m_display.get(), &QGBA::Display::drawingStarted, this, &Window::changeRenderer);
	if (m_config->getOption("lockFrameSize").toInt()) {
		if (m_frameScale > 0) {
			m_display->setMaximumScale(m_frameScale);
		} else {
			if (m_frameSize.isEmpty()) {
				m_frameSize = m_display->size();
			}
			m_display->setMaximumSize(m_frameSize);
		}
	} else {
		m_display->setMaximumSize({});
	}
	m_display->startDrawing(m_controller);

#ifdef ENABLE_SCRIPTING
	if (m_scripting) {
		m_display->installEventFilter(m_scripting.get());
	}
#endif
}

void Window::updateMute() {
	if (!m_controller) {
		return;
	}

	bool mute = m_inactiveMute || m_minimizedMute;

	if (!mute) {
		QString multiplayerAudio = m_config->getQtOption("multiplayerAudio").toString();
		if (multiplayerAudio == QLatin1String("p1")) {
			MultiplayerController* multiplayer = m_controller->multiplayerController();
			mute = multiplayer && multiplayer->attached() > 1 && m_playerId;
		} else if (multiplayerAudio == QLatin1String("active")) {
			mute = !m_multiActive;
		}
	}

	m_controller->overrideMute(mute);
}

void Window::setLogo() {
	m_screenWidget->setPixmap(m_logo);
	m_screenWidget->setDimensions(m_logo.width(), m_logo.height());
	centralWidget()->unsetCursor();
}

void Window::delayedCleanup() {
	// Destroy the controller after everything else has cleaned up, except for the display
	m_cleanupController.reset();
	// The display needs to be cleaned up last so the core can clean up the OpenGL resources
	m_cleanupDisplay.reset();
}

WindowBackground::WindowBackground(QWidget* parent)
	: QWidget(parent)
{
}

void WindowBackground::setPixmap(const QPixmap& pmap) {
	m_pixmap = pmap;
	update();
}

void WindowBackground::setSizeHint(const QSize& hint) {
	m_sizeHint = hint;
}

QSize WindowBackground::sizeHint() const {
	return m_sizeHint;
}

void WindowBackground::setDimensions(int width, int height) {
	m_aspectWidth = width;
	m_aspectHeight = height;
}

void Window::showAIInteraction(const QString& text) {
	if (m_display) m_display->showAIInteraction(text);
}

void Window::setAIObjective(const QString& text) {
	m_aiObjective = text;
	if (m_display)
		m_display->setAIObjective(text);
}

void WindowBackground::paintEvent(QPaintEvent* event) {
	QWidget::paintEvent(event);
	const QPixmap& logo = pixmap();
	QPainter painter(this);
	painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
	painter.fillRect(QRect(QPoint(), size()), Qt::black);
	QRect full(clampSize(QSize(m_aspectWidth, m_aspectHeight), size(), true, false));
	painter.drawPixmap(full, logo);
}
