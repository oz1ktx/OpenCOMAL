#pragma once

#include <QList>
#include <QMetaType>
#include <QString>
#include <QStringList>

/// One table of a backend's debug state, shown as a tab in the debug panel:
/// COMAL variables, Z80 registers, a memory window...
struct DebugTable {
    QString title;              ///< Tab name; identifies the table
    QStringList columns;        ///< Column headers
    QList<QStringList> rows;
    QList<int> sourceLines;     ///< Per row, 0 for none; activating the row shows that line
    int currentRow{-1};         ///< Row shown in bold (the current frame or instruction)
};

/// What a backend shows in the debug panel. Without rows it is the layout:
/// the tables a backend has, shown empty until the program pauses.
using DebugState = QList<DebugTable>;

Q_DECLARE_METATYPE(DebugTable)
