
#pragma once
#include <QMainWindow>
#include <memory>
#include "comal_lsp_client.h"
#include "language_profile.h"

class QTabWidget;
class QDockWidget;
class QLabel;
class QAction;
class QIcon;
class CodeEditorPanel;
class DirectCommandPanel;
class GraphicsPanel;
class DebugPanel;
class FileBrowserPanel;
class HelpPanel;
class AssemblyOutputPanel;
class RunWorker;
class QtIO;
class SettingsDialog;

namespace comal::graphics { class Scene; }
namespace comal::runtime { class Interpreter; }

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    ComalLspClient *lspClient_ = nullptr;
    void createMenus();
    void createToolBar();
    void createStatusBar();
    void createPanels();
    void restoreDefaultLayout();
    void connectRunWorker();
    void updateRunActionVisual(bool running);
    void updateLanguageViews(const QString &filePath);   // the editor's current file changed
    void showLanguageViews(LanguageId language);       // debug tabs and docks for one language

    void startProgram(const QString &title, bool singleStep);   // a new run of the editor's program
    void startSingleStepRun(const QString &title);
    void beginProgramConsole();   // after worker_ is set up: lines or keys, as its backend reads them
    void endProgramConsole();
    void onInputRequested(const QString &prompt);   // a program waits for a line
    
    // Settings persistence
    void saveWindowState();
    void restoreWindowState();
    void applyFontSettingsFromDialog(SettingsDialog *dialog);
    QString currentCpmDrivePath() const;
    void applyLanguageSettings(LanguageId language);   // the worker gets the language's own settings
    void showLanguageHelp();                           // the Help panel's start page for the editor's language
    bool reportCpm3() const;

    // Central widget
    CodeEditorPanel *codeEditor_;

    // Dockable panels
    QDockWidget *directCommandDock_;
    QDockWidget *graphicsDock_;
    QDockWidget *debugDock_;
    QDockWidget *fileBrowserDock_;
    QDockWidget *helpDock_;
    QDockWidget *assemblyOutputDock_{nullptr};
    LanguageId viewLanguage_{LanguageId::Z80Assembly};   // whose views are shown
    bool assemblyOutputWanted_{false};   // Assembly Output was open when COMAL views took over

    DirectCommandPanel *directCommand_;
    GraphicsPanel      *graphics_;
    DebugPanel         *debug_{nullptr};
    FileBrowserPanel   *fileBrowser_;
    HelpPanel          *help_;
    AssemblyOutputPanel *assemblyOutput_;

    // Runtime worker
    RunWorker *worker_{nullptr};
    bool lastActionWasDirectCommand_{false};
    bool assembleOnly_{false};   // the worker assembles without running (Program > Assemble)
    QString findText_;           // the last text searched for (Find, Find Next)

    // Persistent interpreter and I/O backend shared across all worker executions
    // This allows PROCs defined in one run to be callable from direct commands
    QtIO *persistentIO_{nullptr};
    std::shared_ptr<comal::runtime::Interpreter> persistentInterp_;

    // Persistent graphics scene (shared across direct commands)
    std::unique_ptr<comal::graphics::Scene> persistentScene_;

    // Status bar widgets
    QLabel *posLabel_;
    QLabel *stateLabel_;

    // Main toolbar run action state
    QAction *runAction_{nullptr};
    QIcon runIdleIcon_;
    QIcon runActiveIcon_;
    
    // Assembly toolbar actions
    QAction *stopAction_{nullptr};
    QAction *breakAction_{nullptr};
    QAction *continueAction_{nullptr};
    QAction *stepIntoAction_{nullptr};
    QAction *stepOverAction_{nullptr};
    QAction *assembleAction_{nullptr};
    QAction *rebuildAction_{nullptr};

private slots:
    void onNew();
    void onOpen();
    void onSave();
    void onSaveAs();
    void onCloseTab();
    void onRun();
    void onCpmPrompt();
    void onStop();
    void onBreak(); // Break handler
    void onStepInto();
    void onStepOver();
    void onContinue();
    void onFormatSource();
    void onClearGraphics();
    void onSavePngGraphics();
    void onSaveSvgGraphics();
    void onClearOutput();
    void onResetLayout();
    void onRunFinished();
    void onRunError(const QString &message, int lineNumber);
    void onExecutionPaused(int lineNumber);
    void onDirectCommand(const QString &command);
    void updateCursorPos(int line, int col);
    void onSettings();
    
    // Assembly workflow handlers
    void onAssemblyStarted(const QString &sourcePath);
    void onAssemblySucceeded(const QString &outputPath, const QString &listingPath, double elapsedSeconds, const QString &consoleOutput);
    void onAssemblyFailed(const QString &errorMessage, int errorLine, const QString &consoleOutput);
    
    // Assembly toolbar actions
    void onAssemble();
    void onFind();
    void onFindNext();
    void onQuickReference();
    void onAbout();
    void onRebuild();
};
