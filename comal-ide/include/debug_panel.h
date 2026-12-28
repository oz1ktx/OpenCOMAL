#pragma once

#include <QHash>
#include <QVector>
#include <QWidget>

#include "debug_state.h"

class QTreeWidget;
class QTabWidget;

/// Debug panel: one tab per table of the running backend's debug state
/// (COMAL variables and call stack, Z80 registers, memory...), and the
/// editor's breakpoints.
class DebugPanel : public QWidget {
    Q_OBJECT

public:
    explicit DebugPanel(QWidget *parent = nullptr);

public slots:
    /// Show these tables, empty (a backend's layout). Others go away.
    void showTables(const DebugState &layout);
    /// Fill the tables with the state at a pause.
    void updateTables(const DebugState &state);
    /// Empty all tables.
    void clearTables();
    void updateBreakpoints(const QString &filePath, const QVector<int> &lines);

signals:
    /// A row with a source line was activated (double-clicked).
    void lineActivated(int lineNumber);

private:
    QTreeWidget *tableTree(const DebugTable &table);   // finds or adds the tab

    QTabWidget  *tabs_;
    QTreeWidget *breakpoints_;
    QHash<QString, QTreeWidget *> tables_;   // by title
};
