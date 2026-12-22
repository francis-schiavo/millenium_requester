/// @file
/// Tab widget hosting one `RequestEditor` per open request.
#pragma once

#include "mr/core/collection.h"

#include <QHash>
#include <QString>
#include <QTabWidget>

namespace mr::ui {

class RequestEditor;

/// Closable, movable tabs of request editors; scratch (unsaved) or tied to a collection item.
class RequestTabs : public QTabWidget {
    Q_OBJECT
  public:
    /// Creates the widget with one scratch tab.
    explicit RequestTabs(QWidget* parent = nullptr);

    /// Destroys all tabs.
    ~RequestTabs() override;

    /// Opens a new unsaved "Untitled" GET request tab and focuses it.
    RequestEditor* openScratch();

    /// Opens `item` for `collectionDir` + `path`, or focuses and returns the existing tab.
    RequestEditor* openItem(const QString& collectionDir, const core::ItemPath& path,
                            const core::RequestItem& item);

    /// The editor of the current tab, or nullptr.
    [[nodiscard]] RequestEditor* currentEditor() const;

    /// The editor opened for exactly `collectionDir` + `path`, or nullptr.
    [[nodiscard]] RequestEditor* editorFor(const QString& collectionDir,
                                           const core::ItemPath& path) const;

    /// Points the tab opened for `from` at `to` (after a rename or move).
    void retarget(const QString& collectionDir, const core::ItemPath& from,
                  const core::ItemPath& to);

    /// Shows or hides the "• " unsaved marker on the tab of `editor`.
    void setModified(RequestEditor* editor, bool modified);

    /// Recomputes the tab text of `editor` from its method and name.
    void refreshTitle(RequestEditor* editor);

  signals:
    /// The current tab changed (nullptr only while the last tab is being replaced).
    void currentEditorChanged(mr::ui::RequestEditor* editor);
    /// `editor` is about to be destroyed because its tab was closed.
    void aboutToClose(mr::ui::RequestEditor* editor);
    /// An editor emitted a status message.
    void statusMessage(QString message);
    /// An editor started or finished a request.
    void busyChanged(mr::ui::RequestEditor* editor, bool busy);

  protected:
    /// Closes a tab on middle-click on the tab bar.
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    struct TabInfo {
        QString collectionDir;
        core::ItemPath path;
        bool modified = false;
    };

    RequestEditor* addEditor(const core::RequestItem& item, const TabInfo& info);
    void closeTabAt(int index);
    void cycle(int step);

    QHash<RequestEditor*, TabInfo> infos_;
};

} // namespace mr::ui
