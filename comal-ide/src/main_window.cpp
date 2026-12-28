#include "main_window.h"
#include "code_editor_panel.h"
#include "direct_command_panel.h"
#include "graphics_panel.h"
#include "debug_panel.h"
#include "file_browser_panel.h"
#include "help_panel.h"
#include "assembly_output_panel.h"
#include "run_worker.h"
#include "qt_io.h"
#include "settings_dialog.h"
#include "comal_scene_model.h"
#include "comal_interpreter.h"

#include <QMenuBar>
#include <QToolBar>
#include <QStatusBar>
#include <QDockWidget>
#include <QLabel>
#include <QAction>
#include <QIcon>
#include <QKeySequence>
#include <QFileDialog>
#include <QPainter>
#include <QPixmap>
#include <QSettings>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QSettings>
#include <QStyle>
#include <Qsci/qsciscintilla.h>

namespace {

QString resolveComalLspPath()
{
    const QString appDir = QCoreApplication::applicationDirPath();
    const QStringList candidates {
        "/usr/bin/comal-lsp",
        QDir(appDir).filePath("comal-lsp"),
        QDir(appDir).filePath("../comal-lsp/comal-lsp"),
    };

    for (const QString &candidate : candidates) {
        const QFileInfo info(candidate);
        if (info.exists() && info.isFile() && info.isExecutable()) {
            return info.absoluteFilePath();
        }
    }

    // Keep startup resilient even when discovery fails.
    return candidates.first();
}

QString extractHoverText(const QJsonObject &hover)
{
    const QJsonValue contentsValue = hover.value("contents");

    if (contentsValue.isString()) {
        return contentsValue.toString();
    }

    if (contentsValue.isObject()) {
        const QJsonObject contentsObj = contentsValue.toObject();
        if (contentsObj.value("value").isString()) {
            return contentsObj.value("value").toString();
        }
        return {};
    }

    if (contentsValue.isArray()) {
        QStringList parts;
        const QJsonArray partsArray = contentsValue.toArray();
        for (const QJsonValue &part : partsArray) {
            if (part.isString()) {
                const QString text = part.toString().trimmed();
                if (!text.isEmpty()) {
                    parts.append(text);
                }
                continue;
            }
            if (part.isObject()) {
                const QJsonObject obj = part.toObject();
                if (obj.value("value").isString()) {
                    const QString text = obj.value("value").toString().trimmed();
                    if (!text.isEmpty()) {
                        parts.append(text);
                    }
                }
            }
        }
        return parts.join("\n\n");
    }

    return {};
}

QIcon makeRunStateIcon(bool running)
{
    QPixmap pm(20, 20);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (running) {
        // Running: orange circular badge with pause bars.
        p.setBrush(QColor(255, 153, 0));
        p.setPen(Qt::NoPen);
        p.drawEllipse(1, 1, 18, 18);

        p.setBrush(Qt::white);
        p.drawRoundedRect(QRectF(7, 5, 2.8, 10), 0.8, 0.8);
        p.drawRoundedRect(QRectF(11.2, 5, 2.8, 10), 0.8, 0.8);
    } else {
        // Idle: green circular badge with play triangle.
        p.setBrush(QColor(46, 160, 67));
        p.setPen(Qt::NoPen);
        p.drawEllipse(1, 1, 18, 18);

        QPolygonF play;
        play << QPointF(8, 6) << QPointF(8, 14) << QPointF(14.5, 10);
        p.setBrush(Qt::white);
        p.drawPolygon(play);
    }

    return QIcon(pm);
}

} // namespace

MainWindow::~MainWindow() = default;

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , persistentScene_(std::make_unique<comal::graphics::Scene>())
    , persistentIO_(new QtIO)
    , persistentInterp_(std::make_shared<comal::runtime::Interpreter>())
{
    setWindowTitle("OpenCOMAL IDE");
    resize(1280, 800);

    // Set up the persistent I/O backend on the persistent interpreter
    persistentInterp_->setIO(std::unique_ptr<comal::runtime::IOInterface>(persistentIO_));

    createPanels();
    createMenus();

    createToolBar();
    createStatusBar();
    restoreDefaultLayout();

    // Wire the persistent I/O signals to the output panel
    connect(persistentIO_, &QtIO::textOutput,
            directCommand_, &DirectCommandPanel::appendOutput,
            Qt::QueuedConnection);

    connect(persistentIO_, &QtIO::screenCleared, directCommand_, [this]() {
        directCommand_->clearOutputPanel();
    }, Qt::QueuedConnection);

    connect(persistentIO_, &QtIO::cursorMoved, directCommand_, [this](int r, int c) {
        directCommand_->appendOutput(
            QString("\033[%1;%2H").arg(r).arg(c));
    }, Qt::QueuedConnection);

    connect(persistentIO_, &QtIO::inputRequested, this, &MainWindow::onInputRequested,
            Qt::QueuedConnection);

    // LSP client setup
    lspClient_ = new ComalLspClient(this);
    codeEditor_->setLspClient(lspClient_);
    connect(lspClient_, &ComalLspClient::hoverReceived, this,
            [this](const QString &, const QJsonObject &hover) {
                if (codeEditor_->currentLanguage() != LanguageId::Comal) {
                    return;
                }
                const QString hoverText = extractHoverText(hover);
                if (!hoverText.trimmed().isEmpty()) {
                    help_->showLspHoverHelp(hoverText);
                }
            });
    lspClient_->startServer(resolveComalLspPath());

    // Restore window state and settings from previous session
    restoreWindowState();

    // The restored layout may show Z80 views; take them away for COMAL.
    viewLanguage_ = LanguageId::Z80Assembly;
    showLanguageViews(codeEditor_->currentLanguage());
}

// ── Menus ───────────────────────────────────────────────────────────

void MainWindow::createMenus()
{
    // File
    auto *fileMenu = menuBar()->addMenu(tr("&File"));
    fileMenu->addAction(tr("&New"), QKeySequence::New, this, &MainWindow::onNew);
    fileMenu->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::onOpen);
    fileMenu->addAction(tr("&Save"), QKeySequence::Save, this, &MainWindow::onSave);
    fileMenu->addAction(tr("Save &As..."), this, &MainWindow::onSaveAs);
    fileMenu->addSeparator();
    fileMenu->addAction(tr("Recent Files"))->setEnabled(false);
    fileMenu->addSeparator();
    fileMenu->addAction(tr("&Close"), QKeySequence::Close, this, &MainWindow::onCloseTab);
    fileMenu->addAction(tr("E&xit"), QKeySequence::Quit, this, &QWidget::close);

    // Edit
    auto *editMenu = menuBar()->addMenu(tr("&Edit"));
    editMenu->addAction(tr("&Undo"), QKeySequence::Undo, this, [this]{
        if (auto *e = codeEditor_->currentEditor()) e->undo();
    });
    editMenu->addAction(tr("&Redo"), QKeySequence::Redo, this, [this]{
        if (auto *e = codeEditor_->currentEditor()) e->redo();
    });
    editMenu->addSeparator();
    editMenu->addAction(tr("Cu&t"), QKeySequence::Cut, this, [this]{
        if (auto *e = codeEditor_->currentEditor()) e->cut();
    });
    editMenu->addAction(tr("&Copy"), QKeySequence::Copy, this, [this]{
        if (auto *e = codeEditor_->currentEditor()) e->copy();
    });
    editMenu->addAction(tr("&Paste"), QKeySequence::Paste, this, [this]{
        if (auto *e = codeEditor_->currentEditor()) e->paste();
    });
    editMenu->addSeparator();
    editMenu->addAction(tr("&Find/Replace..."), QKeySequence::Find, this, []{});
    editMenu->addSeparator();
    editMenu->addAction(tr("Format &Source"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), this, &MainWindow::onFormatSource);
    editMenu->addSeparator();
    editMenu->addAction(tr("Clear &Output"), this, &MainWindow::onClearOutput);

    // Program
    auto *progMenu = menuBar()->addMenu(tr("&Program"));
    // These actions are shared with the toolbar. A second action with the same
    // shortcut would make the key ambiguous, and Qt then triggers neither.
    runAction_ = progMenu->addAction(tr("&Run"), QKeySequence(Qt::Key_F5), this, &MainWindow::onRun);
    assembleAction_ = progMenu->addAction(tr("&Assemble"), QKeySequence(Qt::CTRL | Qt::Key_F9), this, &MainWindow::onAssemble);
    assembleAction_->setVisible(false);
    rebuildAction_ = progMenu->addAction(tr("&Rebuild and Run"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F9), this, &MainWindow::onRebuild);
    rebuildAction_->setVisible(false);
    progMenu->addSeparator();
    stopAction_ = progMenu->addAction(tr("&Stop"), QKeySequence(Qt::SHIFT | Qt::Key_F5), this, &MainWindow::onStop);
    breakAction_ = progMenu->addAction(tr("&Break"), QKeySequence(Qt::Key_F6), this, &MainWindow::onBreak);
    // F5 belongs to Run, which continues a paused program.
    continueAction_ = progMenu->addAction(tr("&Continue"), this, &MainWindow::onContinue);
    progMenu->addSeparator();
    stepIntoAction_ = progMenu->addAction(tr("Step &Into"), QKeySequence(Qt::Key_F11), this, &MainWindow::onStepInto);
    stepOverAction_ = progMenu->addAction(tr("Step &Over"), QKeySequence(Qt::Key_F10), this, &MainWindow::onStepOver);
    progMenu->addSeparator();
    progMenu->addAction(tr("Toggle &Breakpoint"), QKeySequence(Qt::Key_F9), this, [this]{
        if (codeEditor_)
            codeEditor_->toggleBreakpointAtCurrentLine();
    });

    progMenu->addSeparator();
    progMenu->addAction(tr("CP/&M Command Prompt"), this, &MainWindow::onCpmPrompt);

    // Graphics
    auto *graphicsMenu = menuBar()->addMenu(tr("&Graphics"));
    graphicsMenu->addAction(tr("&Clear Canvas"), this, &MainWindow::onClearGraphics);
    graphicsMenu->addSeparator();
    graphicsMenu->addAction(tr("Save as &PNG..."), this, &MainWindow::onSavePngGraphics);
    graphicsMenu->addAction(tr("Save as &SVG..."), this, &MainWindow::onSaveSvgGraphics);

    // View — toggle each dock panel
    auto *viewMenu = menuBar()->addMenu(tr("&View"));
    viewMenu->addAction(directCommandDock_->toggleViewAction());
    viewMenu->addAction(graphicsDock_->toggleViewAction());
    viewMenu->addAction(debugDock_->toggleViewAction());
    viewMenu->addAction(fileBrowserDock_->toggleViewAction());
    viewMenu->addAction(helpDock_->toggleViewAction());
    viewMenu->addAction(assemblyOutputDock_->toggleViewAction());
    viewMenu->addSeparator();
    viewMenu->addAction(tr("&Reset Layout"), this, &MainWindow::onResetLayout);

    // Settings
    auto *settingsMenu = menuBar()->addMenu(tr("&Settings"));
    settingsMenu->addAction(tr("&Fonts && Colors..."), this, &MainWindow::onSettings);
    settingsMenu->addSeparator();
    settingsMenu->addAction(tr("&Editor Preferences..."))->setEnabled(false);
    settingsMenu->addAction(tr("&Key Bindings..."))->setEnabled(false);

    // Help
    auto *helpMenu = menuBar()->addMenu(tr("&Help"));
    helpMenu->addAction(tr("COMAL &Quick Reference"), this, []{});
    helpMenu->addSeparator();
    helpMenu->addAction(tr("&About OpenCOMAL IDE"), this, []{});
}

// ── Toolbar ─────────────────────────────────────────────────────────

void MainWindow::createToolBar()
{
    auto *tb = addToolBar(tr("Main Toolbar"));
    tb->setObjectName("MainToolBar");
    tb->setIconSize(QSize(20, 20));

    // Prefer desktop theme icons, with Qt standard icons as coherent fallbacks.
    auto makeActionIcon = [this](const QString &themeIcon, QStyle::StandardPixmap fallback) -> QIcon {
        QIcon icon = QIcon::fromTheme(themeIcon);
        if (!icon.isNull()) {
            return icon;
        }
        return style()->standardIcon(fallback);
    };

    runIdleIcon_ = makeRunStateIcon(false);
    runActiveIcon_ = makeRunStateIcon(true);

    // ── Run / Build ──
    runAction_->setIcon(runIdleIcon_);
    runAction_->setToolTip(tr("Run program (F5)"));
    tb->addAction(runAction_);

    // ── Assembly (Assemble, Rebuild) — Z80 only ──
    assembleAction_->setIcon(makeActionIcon("run-build", QStyle::SP_ArrowRight));
    assembleAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F9));
    assembleAction_->setToolTip(tr("Assemble Z80 source (Ctrl+F9)"));
    tb->addAction(assembleAction_);

    rebuildAction_->setIcon(makeActionIcon("view-refresh", QStyle::SP_BrowserReload));
    rebuildAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F9));
    rebuildAction_->setToolTip(tr("Rebuild and run (Ctrl+Shift+F9)"));
    tb->addAction(rebuildAction_);

    tb->addSeparator();

    // ── Execution Control (Stop, Break, Continue) ──
    stopAction_->setIcon(makeActionIcon("media-playback-stop", QStyle::SP_MediaStop));
    stopAction_->setToolTip(tr("Stop program (Shift+F5)"));
    tb->addAction(stopAction_);

    breakAction_->setIcon(makeActionIcon("media-playback-pause", QStyle::SP_MediaPause));
    breakAction_->setToolTip(tr("Break execution (F6)"));
    tb->addAction(breakAction_);

    // ── Stepping (Step Into, Step Over, Continue) ──
    stepIntoAction_->setIcon(makeActionIcon("go-down", QStyle::SP_ArrowDown));
    stepIntoAction_->setToolTip(tr("Step into (F11)"));
    tb->addAction(stepIntoAction_);

    stepOverAction_->setIcon(makeActionIcon("go-next", QStyle::SP_ArrowForward));
    stepOverAction_->setToolTip(tr("Step over (F10)"));
    tb->addAction(stepOverAction_);

    continueAction_->setIcon(makeActionIcon("media-playback-start", QStyle::SP_MediaPlay));
    continueAction_->setToolTip(tr("Continue execution (F5)"));
    tb->addAction(continueAction_);

    tb->addSeparator();

    // ── Source Code (Format) ──
    auto *formatAction = tb->addAction(
        makeActionIcon("document-properties", QStyle::SP_FileDialogDetailedView),
        tr("Format Source"));
    formatAction->setToolTip(tr("Format source (Ctrl+Shift+F)"));
    connect(formatAction, &QAction::triggered, this, &MainWindow::onFormatSource);

    tb->addSeparator();

    // ── Graphics (Clear Canvas, Save PNG, Save SVG) ──
    auto *clearGraphicsAction = tb->addAction(
        makeActionIcon("edit-clear", QStyle::SP_DialogResetButton),
        tr("Clear Canvas"));
    clearGraphicsAction->setToolTip(tr("Clear graphics canvas"));
    connect(clearGraphicsAction, &QAction::triggered, this, &MainWindow::onClearGraphics);

    auto *savePngAction = tb->addAction(
        makeActionIcon("document-save", QStyle::SP_DialogSaveButton),
        tr("Save as PNG..."));
    savePngAction->setToolTip(tr("Save graphics as PNG"));
    connect(savePngAction, &QAction::triggered, this, &MainWindow::onSavePngGraphics);

    auto *saveSvgAction = tb->addAction(
        makeActionIcon("document-save-as", QStyle::SP_DialogSaveButton),
        tr("Save as SVG..."));
    saveSvgAction->setToolTip(tr("Save graphics as SVG"));
    connect(saveSvgAction, &QAction::triggered, this, &MainWindow::onSaveSvgGraphics);

    updateRunActionVisual(false);
    updateLanguageViews(codeEditor_->currentFilePath());
}

void MainWindow::updateRunActionVisual(bool running)
{
    if (!runAction_) return;

    runAction_->setIcon(running ? runActiveIcon_ : runIdleIcon_);
    runAction_->setToolTip(running ? tr("Program is running (F5 continues when paused)") : tr("Run program (F5)"));
}

void MainWindow::updateLanguageViews(const QString &filePath)
{
    const QString lower = filePath.toLower();
    const bool isAssembly = lower.endsWith(".asm") || lower.endsWith(".z80") || lower.endsWith(".s");
    
    if (assembleAction_)
        assembleAction_->setVisible(isAssembly);
    if (rebuildAction_)
        rebuildAction_->setVisible(isAssembly);

    // While a program runs, its views stay (see beginProgramConsole).
    if (!(worker_ && worker_->isRunning()))
        showLanguageViews(detectLanguageFromFilePath(filePath));
}

void MainWindow::showLanguageViews(LanguageId language)
{
    if (!debug_ || !assemblyOutputDock_)
        return;
    const bool z80 = language == LanguageId::Z80Assembly;
    debug_->setLanguage(language);
    if (!z80 && viewLanguage_ == LanguageId::Z80Assembly) {
        assemblyOutputWanted_ = assemblyOutputDock_->isVisible();
        assemblyOutputDock_->hide();
    } else if (z80 && viewLanguage_ != LanguageId::Z80Assembly && assemblyOutputWanted_) {
        assemblyOutputDock_->show();
    }
    assemblyOutputDock_->toggleViewAction()->setVisible(z80);
    viewLanguage_ = language;
}

// ── Status bar ──────────────────────────────────────────────────────

void MainWindow::createStatusBar()
{
    statusBar()->showMessage(tr("Ready"));
    posLabel_ = new QLabel(tr("Ln 1, Col 1"));
    posLabel_->setFrameStyle(QFrame::Panel | QFrame::Sunken);
    statusBar()->addPermanentWidget(posLabel_);

    stateLabel_ = new QLabel(tr("Ready"));
    stateLabel_->setFrameStyle(QFrame::Panel | QFrame::Sunken);
    statusBar()->addPermanentWidget(stateLabel_);
}

// ── Panels ──────────────────────────────────────────────────────────

void MainWindow::createPanels()
{
    // Central: code editor (tabbed)
    codeEditor_ = new CodeEditorPanel(this);
    setCentralWidget(codeEditor_);

    // Direct Command / Output — bottom
    directCommand_ = new DirectCommandPanel;
    directCommandDock_ = new QDockWidget(tr("Console"), this);
    directCommandDock_->setObjectName("DirectCommandDock");
    directCommandDock_->setWidget(directCommand_);

    // Graphics canvas — right
    graphics_ = new GraphicsPanel;
    graphicsDock_ = new QDockWidget(tr("Graphics"), this);
    graphicsDock_->setObjectName("GraphicsDock");
    graphicsDock_->setWidget(graphics_);

    // Debug — bottom-right
    debug_ = new DebugPanel;
    debugDock_ = new QDockWidget(tr("Debug"), this);
    debugDock_->setObjectName("DebugDock");
    debugDock_->setWidget(debug_);

    // File browser — left
    fileBrowser_ = new FileBrowserPanel;
    fileBrowserDock_ = new QDockWidget(tr("Files"), this);
    fileBrowserDock_->setObjectName("FilesDock");
    fileBrowserDock_->setWidget(fileBrowser_);

    connect(fileBrowser_, &FileBrowserPanel::fileDoubleClicked,
            codeEditor_,  &CodeEditorPanel::openFile);

    // Cursor position tracking
    connect(codeEditor_, &CodeEditorPanel::cursorPositionChanged,
            this,        &MainWindow::updateCursorPos);
    
    // Assembly button visibility based on current file type
    connect(codeEditor_, &CodeEditorPanel::currentFileChanged,
           this,        &MainWindow::updateLanguageViews);

    // Breakpoints → debug panel
    connect(codeEditor_, &CodeEditorPanel::breakpointsChanged,
            debug_, &DebugPanel::updateBreakpoints,
            Qt::QueuedConnection);

    // Keep running interpreter in sync with breakpoint changes while running.
    connect(codeEditor_, &CodeEditorPanel::breakpointsChanged, this, [this](const QString &, const QVector<int> &lines) {
        if (worker_ && worker_->isRunning()) {
            worker_->setBreakpoints(std::vector<int>(lines.begin(), lines.end()));
        }
    });

    // Update debug panel when user switches files
    connect(codeEditor_, &CodeEditorPanel::currentFileChanged, this, [this](const QString &filePath) {
        if (!debug_) return;
        debug_->updateBreakpoints(filePath, codeEditor_->breakpointsForCurrentFile());
    });

    // Help — right
    help_ = new HelpPanel;
    helpDock_ = new QDockWidget(tr("Help"), this);
    helpDock_->setObjectName("HelpDock");
    helpDock_->setWidget(help_);

    // Contextual keyword help from editor cursor position (independent of LSP hover).
    connect(codeEditor_, &CodeEditorPanel::keywordUnderCursorChanged, this, [this](const QString &keyword) {
        if (codeEditor_->currentLanguage() == LanguageId::Comal) {
            help_->showKeywordHelp(keyword);
        }
    });
    connect(codeEditor_, &CodeEditorPanel::currentFileChanged, this, [this](const QString &) {
        if (codeEditor_->currentLanguage() == LanguageId::Comal) {
            help_->showKeywordHelp(QString());
            return;
        }
        help_->showAssemblyHelpPlaceholder();
    });

    // Assembly output — bottom (tabbed with direct command)
    assemblyOutput_ = new AssemblyOutputPanel;
    assemblyOutputDock_ = new QDockWidget(tr("Assembly Output"), this);
    assemblyOutputDock_->setObjectName("AssemblyOutputDock");
    assemblyOutputDock_->setWidget(assemblyOutput_);

    // Direct command execution (when no program is running)
    connect(directCommand_, &DirectCommandPanel::lineEntered,
            this, &MainWindow::onDirectCommand);

    // A line typed in the console terminal for COMAL INPUT
    connect(directCommand_, &DirectCommandPanel::inputEntered, this, [this](const QString &line) {
        if (!worker_ || !worker_->isRunning() || !worker_->io())
            return;
        if (worker_->isSuspended())
            stateLabel_->setText(tr("Paused"));   // Break was pressed during INPUT
        worker_->io()->provideInput(line);
    });

    // Keys typed in the console terminal while a Z80 program runs
    connect(directCommand_, &DirectCommandPanel::programKeys, this, [this](const QByteArray &keys) {
        if (worker_ && worker_->isRunning())
            worker_->provideZ80Keys(keys);
    });

    // GraphicsPanel clear request → clear the persistent scene too
    connect(graphics_, &GraphicsPanel::clearRequested, this, [this]() {
        persistentScene_->clear();
        graphics_->clearCanvas();
    });
}

// ── Default layout ──────────────────────────────────────────────────
//
//  ┌──────────┬────────────────────────┬──────────────┐
//  │  Files   │     Code Editor        │  Graphics    │
//  │  (left)  │     (central, tabs)    │  (right)     │
//  │          │                        │              │
//  │          │                        ├──────────────┤
//  │          │                        │  Help        │
//  │          │                        │  (right-bot) │
//  │          ├────────────────────────┼──────────────┤
//  │          │  Direct Command        │  Debug       │
//  │          │  (bottom)              │  (bottom-rt) │
//  └──────────┴────────────────────────┴──────────────┘
//
void MainWindow::restoreDefaultLayout()
{
    addDockWidget(Qt::LeftDockWidgetArea,   fileBrowserDock_);
    addDockWidget(Qt::BottomDockWidgetArea, directCommandDock_);
    addDockWidget(Qt::RightDockWidgetArea,  graphicsDock_);
    addDockWidget(Qt::RightDockWidgetArea,  helpDock_);
    addDockWidget(Qt::BottomDockWidgetArea, debugDock_);
    addDockWidget(Qt::BottomDockWidgetArea, assemblyOutputDock_);

    // Stack help below graphics on the right
    splitDockWidget(graphicsDock_, helpDock_, Qt::Vertical);

    // Put debug and assembly output to the right of direct command at the bottom
    splitDockWidget(directCommandDock_, debugDock_, Qt::Horizontal);
    splitDockWidget(debugDock_, assemblyOutputDock_, Qt::Horizontal);

    // Start with help and assembly output hidden (user can show via View menu)
    helpDock_->hide();
    assemblyOutputDock_->hide();
}

// ── Run / Stop ────────────────────────────────────────────────────────

void MainWindow::connectRunWorker()
{
    auto *io = worker_->io();

    // Only connect I/O signals if this is NOT the persistent I/O
    // (persistent I/O signals are already connected in MainWindow constructor).
    // Only COMAL runs have one.
    if (io && io != persistentIO_) {
        // Output from the runtime → Direct Command panel
        connect(io, &QtIO::textOutput,
                directCommand_, &DirectCommandPanel::appendOutput,
                Qt::QueuedConnection);

        connect(io, &QtIO::screenCleared, directCommand_, [this]() {
            directCommand_->clearOutputPanel();
        }, Qt::QueuedConnection);

        connect(io, &QtIO::cursorMoved, directCommand_, [this](int r, int c) {
            directCommand_->appendOutput(
                QString("\033[%1;%2H").arg(r).arg(c));
        }, Qt::QueuedConnection);

        connect(io, &QtIO::inputRequested, this, &MainWindow::onInputRequested, Qt::QueuedConnection);
    }

    // Execution finished / error
    connect(worker_, &RunWorker::finished,
            this, &MainWindow::onRunFinished, Qt::QueuedConnection);
    connect(worker_, &RunWorker::errorOccurred,
            this, &MainWindow::onRunError, Qt::QueuedConnection);

    // Assembly workflow signals (Z80 only)
    connect(worker_, &RunWorker::assemblyStarted,
            this, &MainWindow::onAssemblyStarted, Qt::QueuedConnection);
    connect(worker_, &RunWorker::assemblySucceeded,
            this, &MainWindow::onAssemblySucceeded, Qt::QueuedConnection);
    connect(worker_, &RunWorker::assemblyFailed,
            this, &MainWindow::onAssemblyFailed, Qt::QueuedConnection);

    // Z80 runtime output → Direct Command panel
    connect(worker_, &RunWorker::z80RuntimeOutput,
            directCommand_, &DirectCommandPanel::appendOutput,
            Qt::QueuedConnection);

    // A Z80 program is blocked on a key: make sure the console can be typed into.
    connect(worker_, &RunWorker::z80InputRequested, this, [this]() {
        directCommandDock_->show();
        directCommandDock_->raise();
        directCommand_->focusTerminal();
    }, Qt::QueuedConnection);

    // Graphics scene changed — re-render the graphics panel
    connect(worker_, &RunWorker::sceneChanged, this, [this]() {
        graphics_->renderScene(worker_->graphicsScene());
        worker_->onSceneRendered();
    }, Qt::QueuedConnection);

    // Execution suspended (break/step) — highlight current line
    connect(worker_, &RunWorker::suspended, this, &MainWindow::onExecutionPaused,
            Qt::QueuedConnection);

    // Variables changed — update debug panel
    connect(worker_, &RunWorker::variablesChanged, debug_, &DebugPanel::updateVariables,
            Qt::QueuedConnection);

    // Call stack changed — update debug panel
    connect(worker_, &RunWorker::callStackChanged, debug_, &DebugPanel::updateCallStack,
            Qt::QueuedConnection);

    connect(worker_, &RunWorker::z80RegistersChanged, debug_, &DebugPanel::updateRegisters,
            Qt::QueuedConnection);
    connect(worker_, &RunWorker::z80FlagsChanged, debug_, &DebugPanel::updateFlags,
            Qt::QueuedConnection);
    connect(worker_, &RunWorker::z80MemoryChanged, debug_, &DebugPanel::updateMemory,
            Qt::QueuedConnection);
    connect(worker_, &RunWorker::z80DisassemblyChanged, debug_, &DebugPanel::updateDisassembly,
            Qt::QueuedConnection);

    // Jump to source line when a call stack frame is activated
    connect(debug_, &DebugPanel::frameActivated, this, [this](int line) {
        codeEditor_->highlightExecutionLine(line);
    }, Qt::QueuedConnection);
}

void MainWindow::onRun()
{
    if (worker_ && worker_->isRunning()) {
        if (worker_->isSuspended())
            onContinue();
        return;
    }

    auto *editor = codeEditor_->currentEditor();
    if (!editor) return;

    QString source = editor->text();
    lastActionWasDirectCommand_ = false;
    directCommand_->appendOutput("\n--- RUN ---\n");
    if (codeEditor_->currentLanguage() == LanguageId::Z80Assembly) {
        directCommandDock_->show();
        directCommandDock_->raise();
    }
    codeEditor_->clearErrorHighlight();
    codeEditor_->clearExecutionHighlight();
    if (codeEditor_->currentLanguage() == LanguageId::Comal) {
        debug_->clearZ80State();
    }
    // Clear scene for full program runs
    persistentScene_->clear();
    graphics_->clearCanvas();
    // Create a fresh worker each run. Do NOT reuse persistentInterp_ here:
    // it retains the previously loaded program and loadSource() will not
    // overwrite progroot, causing the wrong program to run.
    // persistentInterp_ is used only for direct commands.
    delete worker_;
    worker_ = new RunWorker(this);
    worker_->setGraphicsScene(persistentScene_.get());
    worker_->setLanguage(codeEditor_->currentLanguage());
    worker_->setProgramPath(codeEditor_->currentFilePath());
    worker_->setCpmDrivePath(currentCpmDrivePath());
    worker_->setCpm3(reportCpm3());
    worker_->setSource(source);
    {
        auto bps = codeEditor_->breakpointsForCurrentFile();
        worker_->setBreakpoints(std::vector<int>(bps.begin(), bps.end()));
    }
    connectRunWorker();

    stateLabel_->setText(tr("Running"));
    updateRunActionVisual(true);
    beginProgramConsole(codeEditor_->currentLanguage());
    worker_->start();
}

void MainWindow::onCpmPrompt()
{
    if (worker_ && worker_->isRunning()) {
        statusBar()->showMessage(tr("Stop the running program first."), 5000);
        return;
    }

    // Drive A: as for programs: the folder from Settings, else the folder
    // of the current file. Without either, ask.
    QString drive = currentCpmDrivePath();
    if (drive.isEmpty() && !codeEditor_->currentFilePath().isEmpty())
        drive = QFileInfo(codeEditor_->currentFilePath()).absolutePath();
    if (drive.isEmpty())
        drive = QFileDialog::getExistingDirectory(this, tr("Select Folder for CP/M Drive A:"));
    if (drive.isEmpty())
        return;

    lastActionWasDirectCommand_ = false;
    directCommand_->appendOutput(tr("\n--- CP/M%1, drive A: is %2 (EXIT to leave) ---\n")
                                     .arg(reportCpm3() ? tr(" (reports version 3.1)") : QString(), drive));
    delete worker_;
    worker_ = new RunWorker(this);
    worker_->setLanguage(LanguageId::Z80Assembly);
    worker_->setSource(QString());
    worker_->setCpmDrivePath(drive);
    worker_->setCpm3(reportCpm3());
    worker_->setCpmPrompt(true);
    connectRunWorker();

    stateLabel_->setText(tr("Running"));
    updateRunActionVisual(true);
    beginProgramConsole(LanguageId::Z80Assembly);
    worker_->start();
}

void MainWindow::onStop()
{
    if (worker_ && worker_->isRunning()) {
        worker_->requestStop();
        directCommand_->cancelInput();
        stateLabel_->setText(tr("Stopping..."));
    }
}

void MainWindow::beginProgramConsole(LanguageId language)
{
    // The debug views follow the running program, whatever the editor shows.
    showLanguageViews(language);
    // Z80 programs read the keyboard key by key from the terminal (CP/M
    // console); COMAL programs read whole lines from it (INPUT).
    if (language != LanguageId::Z80Assembly) {
        directCommand_->beginComalProgram();
        return;
    }
    directCommandDock_->show();
    directCommandDock_->raise();
    directCommand_->setProgramKeyboard(true);
}

void MainWindow::endProgramConsole()
{
    if (directCommand_->isProgramKeyboard())
        directCommand_->setProgramKeyboard(false);
    directCommand_->endComalProgram();
    showLanguageViews(codeEditor_->currentLanguage());
}

void MainWindow::onInputRequested(const QString &prompt)
{
    if (!worker_ || !worker_->isRunning())
        return;
    directCommandDock_->show();
    directCommandDock_->raise();
    directCommand_->requestLine(prompt);
    if (worker_->isSuspended())
        stateLabel_->setText(tr("Will pause after INPUT"));
}

void MainWindow::onRunFinished()
{
    const bool completedDirectCommand = lastActionWasDirectCommand_;
    lastActionWasDirectCommand_ = false;
    stateLabel_->setText(tr("Ready"));
    updateRunActionVisual(false);
    endProgramConsole();
    codeEditor_->clearExecutionHighlight();

    if (completedDirectCommand)
        directCommand_->focusTerminal();
}

void MainWindow::onRunError(const QString &message, int lineNumber)
{
    const bool completedDirectCommand = lastActionWasDirectCommand_;
    lastActionWasDirectCommand_ = false;
    endProgramConsole();   // first, so the message follows an unfinished INPUT
    QString msg = "\nERROR: " + message;
    if (lineNumber > 0)
        msg += " (line " + QString::number(lineNumber) + ")";
    msg += "\n";
    directCommand_->appendOutput(msg);
    stateLabel_->setText(tr("Error"));
    updateRunActionVisual(false);
    if (completedDirectCommand)
        directCommand_->focusTerminal();

    codeEditor_->clearExecutionHighlight();
    if (lineNumber > 0)
        codeEditor_->highlightErrorLine(lineNumber);
}

void MainWindow::onExecutionPaused(int lineNumber)
{
    codeEditor_->clearErrorHighlight();
    codeEditor_->highlightExecutionLine(lineNumber);
    if (codeEditor_->currentLanguage() == LanguageId::Comal) {
        debug_->clearZ80State();
    }
    stateLabel_->setText(directCommand_->isReadingLine() ? tr("Will pause after INPUT") : tr("Paused"));
}

void MainWindow::onDirectCommand(const QString &command)
{
    if (worker_ && worker_->isRunning()) {
        directCommand_->showPrompt();
        return;
    }

    lastActionWasDirectCommand_ = true;
    if (!worker_) {
        worker_ = new RunWorker(this);
        worker_->setGraphicsScene(persistentScene_.get());
        worker_->setExternalInterpreter(persistentInterp_, persistentIO_);
        worker_->setLanguage(LanguageId::Comal);
        connectRunWorker();
    } else {
        // Reuse existing worker; just set external interpreter again to ensure consistency
        worker_->setExternalInterpreter(persistentInterp_, persistentIO_);
        worker_->setLanguage(LanguageId::Comal);
    }
    debug_->clearZ80State();
    worker_->setProgramPath(codeEditor_->currentFilePath());
    worker_->setCpmDrivePath(currentCpmDrivePath());
    worker_->setCpm3(reportCpm3());
    worker_->setDirectCommand(command);
    stateLabel_->setText(tr("Running"));
    updateRunActionVisual(true);
    beginProgramConsole(LanguageId::Comal);
    worker_->start();
}

void MainWindow::onNew()
{
    codeEditor_->newTab("Untitled");
}

void MainWindow::onOpen()
{
    QString path = QFileDialog::getOpenFileName(
        this, tr("Open File"), QString(),
        tr("Source Files (*.lst *.cml *.prl *.prc *.asm *.z80 *.s *.com);;All Files (*)"));
    if (!path.isEmpty())
        codeEditor_->openFile(path);
}

void MainWindow::onSave()
{
    codeEditor_->saveFile();
}

void MainWindow::onSaveAs()
{
    codeEditor_->saveFileAs();
}

void MainWindow::onCloseTab()
{
    codeEditor_->closeCurrentTab();
}

void MainWindow::updateCursorPos(int line, int col)
{
    posLabel_->setText(tr("Ln %1, Col %2").arg(line).arg(col));
}

void MainWindow::startSingleStepRun(const QString &title)
{
    if (worker_ && worker_->isRunning()) {
        lastActionWasDirectCommand_ = false;
        worker_->setSingleStep(true);
        worker_->requestContinue();
        stateLabel_->setText(tr("Stepping"));
        updateRunActionVisual(true);
        return;
    }

    auto *editor = codeEditor_->currentEditor();
    if (!editor) return;

    QString source = editor->text();
    lastActionWasDirectCommand_ = false;
    directCommand_->appendOutput("\n--- " + title + " ---\n");
    codeEditor_->clearErrorHighlight();
    codeEditor_->clearExecutionHighlight();
    if (codeEditor_->currentLanguage() == LanguageId::Comal) {
        debug_->clearZ80State();
    }
    // Clear scene for full program runs
    persistentScene_->clear();
    graphics_->clearCanvas();
    // Create a fresh worker each run (no persistentInterp_ — see onRun() comment).
    delete worker_;
    worker_ = new RunWorker(this);
    worker_->setGraphicsScene(persistentScene_.get());
    worker_->setLanguage(codeEditor_->currentLanguage());
    worker_->setProgramPath(codeEditor_->currentFilePath());
    worker_->setCpmDrivePath(currentCpmDrivePath());
    worker_->setCpm3(reportCpm3());
    worker_->setSource(source);
    {
        auto bps = codeEditor_->breakpointsForCurrentFile();
        worker_->setBreakpoints(std::vector<int>(bps.begin(), bps.end()));
    }
    worker_->setSingleStep(true);  // Enable single-step mode
    connectRunWorker();

    stateLabel_->setText(tr("Stepping"));
    updateRunActionVisual(true);
    beginProgramConsole(codeEditor_->currentLanguage());
    worker_->start();
}

void MainWindow::onStepInto()
{
    startSingleStepRun(tr("STEP INTO"));
}

void MainWindow::onStepOver()
{
    startSingleStepRun(tr("STEP OVER"));
}

void MainWindow::onFormatSource(){ codeEditor_->formatSource(); }

void MainWindow::onClearGraphics()
{
    persistentScene_->clear();
    graphics_->clearCanvas();
}

void MainWindow::onSavePngGraphics()
{
    graphics_->saveAsPng();
}

void MainWindow::onSaveSvgGraphics()
{
    graphics_->saveAsSvg();
}

void MainWindow::onClearOutput()
{
    directCommand_->clearOutputPanel();
}

void MainWindow::onResetLayout()
{
    // Remove all docks and re-add in default positions
    removeDockWidget(fileBrowserDock_);
    removeDockWidget(directCommandDock_);
    removeDockWidget(graphicsDock_);
    removeDockWidget(debugDock_);
    removeDockWidget(helpDock_);
    restoreDefaultLayout();
    fileBrowserDock_->show();
    directCommandDock_->show();
    graphicsDock_->show();
    debugDock_->show();
}

void MainWindow::onBreak()
{
    if (!worker_ || !worker_->isRunning())
        return;
    worker_->requestBreak();
    stateLabel_->setText(directCommand_->isReadingLine() ? tr("Will pause after INPUT") : tr("Paused (Break)"));
}

void MainWindow::onContinue()
{
    if (worker_ && worker_->isRunning()) {
        worker_->setSingleStep(false);  // Disable single-step when continuing
        worker_->requestContinue();
        stateLabel_->setText(tr("Running"));
        updateRunActionVisual(true);
    }
}

// ── Settings & Persistence ──────────────────────────────────────────

void MainWindow::onSettings()
{
    auto *dialog = new SettingsDialog(this);

    connect(dialog, &SettingsDialog::fontsApplied, this,
            [this](const QFont &editorFont, const QFont &outputFont) {
        if (codeEditor_)
            codeEditor_->applyFontToAllEditors(editorFont);
        if (directCommand_)
            directCommand_->applyFont(outputFont);
    });

    connect(dialog, &SettingsDialog::colorSchemeApplied, directCommand_, &DirectCommandPanel::applyColorScheme);

    if (dialog->exec() == QDialog::Accepted) {
        applyFontSettingsFromDialog(dialog);
    }
    delete dialog;
}

void MainWindow::saveWindowState()
{
    QSettings settings("OpenCOMAL", "IDE");

    // Save window geometry (position and size)
    settings.setValue("MainWindow/Geometry", saveGeometry());
    settings.setValue("MainWindow/WindowState", saveState());

    // Save dock visibility and positions
    settings.setValue("Docks/DirectCommandVisible", directCommandDock_->isVisible());
    settings.setValue("Docks/GraphicsVisible", graphicsDock_->isVisible());
    settings.setValue("Docks/DebugVisible", debugDock_->isVisible());
    settings.setValue("Docks/FileBrowserVisible", fileBrowserDock_->isVisible());
    settings.setValue("Docks/HelpVisible", helpDock_->isVisible());

    settings.sync();
}

void MainWindow::restoreWindowState()
{
    QSettings settings("OpenCOMAL", "IDE");

    // Restore window geometry (position and size)
    QByteArray geometry = settings.value("MainWindow/Geometry", QByteArray()).toByteArray();
    if (!geometry.isEmpty()) {
        restoreGeometry(geometry);
    }

    QByteArray windowState = settings.value("MainWindow/WindowState", QByteArray()).toByteArray();
    if (!windowState.isEmpty()) {
        restoreState(windowState);
    }

    // Restore dock visibility
    bool directCommandVisible = settings.value("Docks/DirectCommandVisible", true).toBool();
    bool graphicsVisible = settings.value("Docks/GraphicsVisible", true).toBool();
    bool debugVisible = settings.value("Docks/DebugVisible", true).toBool();
    bool fileBrowserVisible = settings.value("Docks/FileBrowserVisible", true).toBool();
    bool helpVisible = settings.value("Docks/HelpVisible", false).toBool();

    directCommandDock_->setVisible(directCommandVisible);
    graphicsDock_->setVisible(graphicsVisible);
    debugDock_->setVisible(debugVisible);
    fileBrowserDock_->setVisible(fileBrowserVisible);
    helpDock_->setVisible(helpVisible);

    // Restore font settings and apply them
    QSettings fontSettings("OpenCOMAL", "IDE");
    QString editorFontFamily = fontSettings.value("EditorFont/Family", "Monospace").toString();
    int editorFontSize = fontSettings.value("EditorFont/Size", 11).toInt();
    QString outputFontFamily = fontSettings.value("OutputFont/Family", "Monospace").toString();
    int outputFontSize = fontSettings.value("OutputFont/Size", 11).toInt();

    // Apply editor font
    if (codeEditor_) {
        QFont editorFont(editorFontFamily, editorFontSize);
        codeEditor_->applyFontToAllEditors(editorFont);
    }

    // Apply output panel font
    if (directCommand_) {
        QFont outputFont(outputFontFamily, outputFontSize);
        directCommand_->applyFont(outputFont);
        directCommand_->applyColorScheme(fontSettings.value("OutputPanel/ColorScheme").toString());
    }
}

void MainWindow::applyFontSettingsFromDialog(SettingsDialog *dialog)
{
    QFont editorFont = dialog->editorFont();
    QFont outputFont = dialog->outputFont();

    // Apply editor font to all tabs
    if (codeEditor_) {
        codeEditor_->applyFontToAllEditors(editorFont);
    }

    // Apply output panel font
    if (directCommand_) {
        directCommand_->applyFont(outputFont);
    }
}

QString MainWindow::currentCpmDrivePath() const
{
    QSettings settings("OpenCOMAL", "IDE");
    return settings.value("CpmDrive/HostPath", QString()).toString().trimmed();
}

bool MainWindow::reportCpm3() const
{
    QSettings settings("OpenCOMAL", "IDE");
    return settings.value("CpmDrive/ReportCpm3", false).toBool();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveWindowState();
    QMainWindow::closeEvent(event);
}

// ── Assembly Workflow Handlers ────────────────────────────────────────

void MainWindow::onAssemblyStarted(const QString &sourcePath)
{
    Q_UNUSED(sourcePath);
    stateLabel_->setText(tr("Assembling..."));
    statusBar()->showMessage(tr("Assembling %1").arg(QFileInfo(sourcePath).fileName()));
    assemblyOutput_->clearListing();
}

void MainWindow::onAssemblySucceeded(const QString &outputPath, const QString &listingPath, double elapsedSeconds, const QString &consoleOutput)
{
    const QString message = tr("✓ Assembled in %.2fs").arg(elapsedSeconds);
    stateLabel_->setText(message);
    statusBar()->showMessage(message, 3000);  // Show for 3 seconds
    
    // Display console output in diagnostics tab
    if (!consoleOutput.isEmpty()) {
        assemblyOutput_->displayDiagnostics(consoleOutput);
    }
    
    // Display listing in assembly output panel
    if (!listingPath.isEmpty()) {
        QFile listFile(listingPath);
        if (listFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
            QString listing = QString::fromUtf8(listFile.readAll());
            assemblyOutput_->displayListing(listing);
            listFile.close();
        }
    }
    
    // Display statistics
    QFileInfo outputInfo(outputPath);
    if (outputInfo.exists()) {
        assemblyOutput_->displayStatistics(
            codeEditor_->currentFilePath(),
            elapsedSeconds,
            outputPath,
            outputInfo.size()
        );
    }
    
    // Show assembly output panel
    assemblyOutputDock_->show();
}

void MainWindow::onAssemblyFailed(const QString &errorMessage, int errorLine, const QString &consoleOutput)
{
    Q_UNUSED(errorLine);
    const QString message = tr("✗ Assembly failed: %1").arg(errorMessage);
    stateLabel_->setText(message);
    statusBar()->showMessage(message, 5000);  // Show for 5 seconds
    
    // Display error + console output in diagnostics tab
    QString diagnostics = message + "\n\n";
    if (!consoleOutput.isEmpty()) {
        diagnostics += "Console output:\n";
        diagnostics += consoleOutput;
    }
    assemblyOutput_->displayDiagnostics(diagnostics);
    
    // Show assembly output panel
    assemblyOutputDock_->show();
    
    // TODO: Mark error line in editor (requires public CodeEditorPanel API)
}

void MainWindow::onAssemble()
{
    // Assemble without running (compile-only mode)
    // For now, we just run the program, which triggers assembly as part of normal flow
    // This is a placeholder for future "assembly only" mode
    statusBar()->showMessage(tr("Assembling (compile-only mode not yet implemented)"), 2000);
}

void MainWindow::onRebuild()
{
    // Rebuild and run: delete output files, then run normally
    // This forces re-assembly on the next run
    if (!codeEditor_)
        return;
    
    const auto currentPath = codeEditor_->currentFilePath();
    if (currentPath.isEmpty())
        return;
    
    const QString sourceDir = QFileInfo(currentPath).absolutePath();
    const QString buildDir = QDir(sourceDir).filePath(".opencomal-build");
    
    // Delete the build directory to force re-assembly
    QDir(buildDir).removeRecursively();
    statusBar()->showMessage(tr("Rebuild initiated..."), 1000);
    
    // Run the program (assembly will be re-done)
    onRun();
}
