#pragma once

#include <QAction>
#include <QKeySequence>
#include <QList>
#include <QWidget>
#include <gtest/gtest.h>

/// The one action of `window` (or its children) with the shortcut Ctrl+Return, the Send action;
/// nullptr when there is none. More than one such action fails the calling test (the shortcut
/// would be ambiguous) and returns the first.
inline QAction* sendAction(QWidget& window) {
    const QKeySequence send("Ctrl+Return");
    QList<QAction*> found;
    for (QAction* action : window.findChildren<QAction*>()) {
        if (action->shortcuts().contains(send)) {
            found << action;
        }
    }
    if (found.size() > 1) {
        ADD_FAILURE() << found.size() << " actions have the shortcut Ctrl+Return";
    }
    return found.isEmpty() ? nullptr : found.front();
}
