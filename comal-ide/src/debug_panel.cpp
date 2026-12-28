#include "debug_panel.h"

#include <QHeaderView>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

DebugPanel::DebugPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);

    tabs_ = new QTabWidget(this);

    breakpoints_ = new QTreeWidget;
    breakpoints_->setHeaderLabels({tr("File"), tr("Line"), tr("Condition")});
    breakpoints_->header()->setStretchLastSection(true);
    tabs_->addTab(breakpoints_, tr("Breakpoints"));

    layout->addWidget(tabs_);
}

QTreeWidget *DebugPanel::tableTree(const DebugTable &table)
{
    QTreeWidget *tree = tables_.value(table.title);
    if (!tree) {
        tree = new QTreeWidget;
        tree->header()->setStretchLastSection(true);
        tree->setSelectionMode(QAbstractItemView::SingleSelection);
        connect(tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item, int) {
            const int line = item ? item->data(0, Qt::UserRole).toInt() : 0;
            if (line > 0)
                emit lineActivated(line);
        });
        tabs_->insertTab(tabs_->indexOf(breakpoints_), tree, table.title);   // Breakpoints stays last
        tables_.insert(table.title, tree);
    }
    if (tree->columnCount() != table.columns.size() || tree->headerItem()->text(0) != table.columns.value(0))
        tree->setHeaderLabels(table.columns);
    return tree;
}

void DebugPanel::showTables(const DebugState &layout)
{
    const QString current = tabs_->tabText(tabs_->currentIndex());
    QStringList wanted;
    for (const DebugTable &table : layout)
        wanted << table.title;
    for (auto it = tables_.begin(); it != tables_.end();) {
        if (!wanted.contains(it.key())) {
            tabs_->removeTab(tabs_->indexOf(it.value()));
            delete it.value();
            it = tables_.erase(it);
        } else {
            ++it;
        }
    }
    for (int i = 0; i < layout.size(); ++i) {
        QTreeWidget *tree = tableTree(layout[i]);
        tree->clear();
        tabs_->tabBar()->moveTab(tabs_->indexOf(tree), i);   // in the backend's order
    }
    for (int i = 0; i < tabs_->count(); ++i) {
        if (tabs_->tabText(i) == current) {
            tabs_->setCurrentIndex(i);
            return;
        }
    }
    tabs_->setCurrentIndex(0);
}

void DebugPanel::updateTables(const DebugState &state)
{
    for (const DebugTable &table : state) {
        QTreeWidget *tree = tableTree(table);
        tree->clear();
        for (int row = 0; row < table.rows.size(); ++row) {
            auto *item = new QTreeWidgetItem(table.rows[row]);
            item->setData(0, Qt::UserRole, table.sourceLines.value(row));
            if (row == table.currentRow) {
                QFont font = item->font(0);
                font.setBold(true);
                for (int column = 0; column < table.columns.size(); ++column)
                    item->setFont(column, font);
            }
            tree->addTopLevelItem(item);
        }
    }
}

void DebugPanel::clearTables()
{
    for (QTreeWidget *tree : std::as_const(tables_))
        tree->clear();
}

void DebugPanel::updateBreakpoints(const QString &filePath, const QVector<int> &lines)
{
    breakpoints_->clear();
    for (int line : lines) {
        auto *item = new QTreeWidgetItem({filePath, QString::number(line), QString()});
        breakpoints_->addTopLevelItem(item);
    }
}
