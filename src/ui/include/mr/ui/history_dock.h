/// @file
/// The History dock: the sent requests, newest first.
#pragma once

#include "mr/core/history.h"

#include <QDockWidget>
#include <QString>

class QLineEdit;
class QListWidget;
class QListWidgetItem;

namespace mr::ui {

class HistoryStore;

/// Lists the history (`HH:MM:SS  GET  200  https://…/pets`, errors with `—` and the message),
/// filters it by text, clears it, and asks to reopen an entry on double-click. Fills itself the
/// first time it is shown, so a hidden dock costs nothing.
class HistoryDock : public QDockWidget {
    Q_OBJECT
  public:
    /// Builds the dock for `store` (must outlive it). Object names: `historyDock`,
    /// `historyFilter`, `historyList`, `clearHistoryButton`.
    explicit HistoryDock(HistoryStore* store, QWidget* parent = nullptr);

    /// The list row text of `entry`.
    [[nodiscard]] static QString rowText(const core::HistoryEntry& entry);

  signals:
    /// The user double-clicked an entry (a copy).
    void openRequested(mr::core::HistoryEntry entry);
    /// A one-line message for the status bar ("History cleared").
    void statusMessage(QString message);

  protected:
    /// Fills the list on the first show.
    void showEvent(QShowEvent* event) override;

  private:
    void refresh();
    void applyFilter();
    void onActivated(QListWidgetItem* item);

    HistoryStore* store_;
    QLineEdit* filter_;
    QListWidget* list_;
    bool filled_ = false;
};

} // namespace mr::ui
