#include "test_results_view.h"

#include "mr/scripting/api.h"
#include "mr/scripting/script.h"

#include <QAbstractItemView>
#include <QBrush>
#include <QClipboard>
#include <QColor>
#include <QContextMenuEvent>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QKeySequence>
#include <QList>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QString>
#include <QWidget>
#include <algorithm>
#include <vector>

namespace mr::ui {

TestResultsView::TestResultsView(QWidget* parent) : QListWidget(parent) {
    setSelectionMode(QAbstractItemView::NoSelection);
}

void TestResultsView::setResults(const std::vector<scripting::TestResult>& results) {
    clear();
    for (const scripting::TestResult& result : results) {
        QString text = QString::fromUtf8(result.passed ? "\u2713 " : "\u2717 ") +
                       QString::fromStdString(result.name);
        if (!result.passed && !result.message.empty()) {
            text += QString::fromUtf8(" \u2014 ") + QString::fromStdString(result.message);
        }
        auto* item = new QListWidgetItem(text);
        item->setToolTip(QString::fromStdString(result.origin));
        if (!result.passed) {
            item->setForeground(QBrush(QColor("#c00000")));
        }
        addItem(item);
    }
}

QString TestResultsView::title(const std::vector<scripting::TestResult>& results) {
    if (results.empty()) {
        return "Test Results";
    }
    const auto passed =
        std::ranges::count_if(results, [](const scripting::TestResult& r) { return r.passed; });
    return QString("Test Results (%1/%2)").arg(passed).arg(results.size());
}

ConsoleView::ConsoleView(QWidget* parent) : QListWidget(parent) {
    setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
}

void ConsoleView::setLines(const std::vector<scripting::ConsoleLine>& lines) {
    clear();
    for (const scripting::ConsoleLine& line : lines) {
        QString prefix;
        switch (line.level) {
        case scripting::LogLevel::Info:
            prefix = "[info] ";
            break;
        case scripting::LogLevel::Warn:
            prefix = "[warn] ";
            break;
        case scripting::LogLevel::Error:
            prefix = "[error] ";
            break;
        case scripting::LogLevel::Log:
            break;
        }
        auto* item = new QListWidgetItem(prefix + QString::fromStdString(line.text));
        item->setToolTip(QString::fromStdString(line.origin));
        addItem(item);
    }
}

QString ConsoleView::selectedText() const {
    QStringList texts;
    const QList<QListWidgetItem*> chosen = selectedItems();
    if (chosen.isEmpty()) {
        for (int i = 0; i < count(); ++i) {
            texts << item(i)->text();
        }
    } else {
        for (int i = 0; i < count(); ++i) { // in display order
            if (chosen.contains(item(i))) {
                texts << item(i)->text();
            }
        }
    }
    return texts.join('\n');
}

void ConsoleView::copySelected() const { QGuiApplication::clipboard()->setText(selectedText()); }

void ConsoleView::keyPressEvent(QKeyEvent* event) {
    if (event->matches(QKeySequence::Copy)) {
        copySelected();
        return;
    }
    QListWidget::keyPressEvent(event);
}

void ConsoleView::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    QAction* copy = menu.addAction("Copy");
    copy->setEnabled(count() > 0);
    if (menu.exec(event->globalPos()) == copy) {
        copySelected();
    }
}

} // namespace mr::ui
