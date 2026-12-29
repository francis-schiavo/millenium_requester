/// @file
/// Tab widget hosting one `RequestEditor` per open request.
#pragma once

#include "mr/core/collection.h"
#include "mr/core/environment.h"
#include "mr/core/history.h"
#include "mr/ui/request_controller.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QTabWidget>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

class QMenu;

namespace mr::ui {

class RequestEditor;

/// Closable, movable tabs of request editors; scratch (unsaved) or tied to a collection item.
class RequestTabs : public QTabWidget {
    Q_OBJECT
  public:
    /// Which tabs `closeTabs` closes, relative to the given tab.
    enum class CloseScope : std::uint8_t {
        This,   ///< Only that tab.
        Others, ///< Every tab but that one.
        Left,   ///< Every tab left of it.
        Right,  ///< Every tab right of it.
        All     ///< Every tab (a fresh Untitled tab is left).
    };

    /// Creates the widget with one scratch tab.
    explicit RequestTabs(QWidget* parent = nullptr);

    /// Destroys all tabs.
    ~RequestTabs() override;

    /// Sets how an editor learns what its request inherits (auth, options, collection folder) at
    /// send time; applies to every editor, open now or later. Without it nothing is inherited.
    void setSendContextProvider(std::function<SendContext(RequestEditor*)> provider);

    /// Sets the function that says what a `{{name}}` resolves to in the tab of `editor` (see
    /// `RequestEditor::setVariableDescriber`); applies to every open and future tab.
    void setVariableDescriber(
        std::function<std::optional<core::VariableSource>(RequestEditor*, std::string_view)>
            describer);

    /// Sets the function that lists the variables in scope in the tab of `editor` (see
    /// `RequestEditor::setVariableLister`); applies to every open and future tab.
    void setVariableLister(std::function<std::vector<core::NamedVariable>(RequestEditor*)> lister);

    /// Recolours the placeholders of every tab (variables, environments or globals changed).
    void refreshVariables();

    /// Opens a new unsaved "Untitled" GET request tab and focuses it.
    RequestEditor* openScratch();

    /// Opens a new scratch tab for a history entry, titled `<METHOD> <name or URL> (history)`
    /// (the name is the request's display name when it had one), showing the request as it was
    /// typed and the stored response (or error). Never sends; always a new tab.
    RequestEditor* openFromHistory(const core::HistoryEntry& entry);

    /// Opens `item` for `collectionDir` + `path`, or focuses and returns the existing tab.
    RequestEditor* openItem(const QString& collectionDir, const core::ItemPath& path,
                            const core::RequestItem& item);

    /// The editor of the current tab, or nullptr.
    [[nodiscard]] RequestEditor* currentEditor() const;

    /// The editor opened for exactly `collectionDir` + `path`, or nullptr.
    [[nodiscard]] RequestEditor* editorFor(const QString& collectionDir,
                                           const core::ItemPath& path) const;

    /// Every editor opened for `collectionDir`, in no particular order.
    [[nodiscard]] QList<RequestEditor*> editorsIn(const QString& collectionDir) const;

    /// The collection directory `editor` was opened for; empty for scratch tabs.
    [[nodiscard]] QString collectionDirOf(RequestEditor* editor) const;

    /// The item path `editor` was opened for; empty for scratch tabs.
    [[nodiscard]] core::ItemPath pathOf(RequestEditor* editor) const;

    /// True while `editor`'s edits are not on disk yet (as last set by `setModified`); not shown.
    [[nodiscard]] bool isModified(RequestEditor* editor) const;

    /// Sets why the request in `editor` is not saved (empty: it is, or it only waits for
    /// autosave). A tab with a reason (see `unsavedReason`) has an italic title and the tooltip
    /// `Not saved: <reason>`.
    void setUnsavedReason(RequestEditor* editor, const QString& reason);

    /// The reason set by `setUnsavedReason`, else `typed in a new tab` for a scratch tab the
    /// user typed in (`isTypedScratch`), else empty.
    [[nodiscard]] QString unsavedReason(RequestEditor* editor) const;

    /// Closes the tab of `editor` as if the user had closed it (emits `aboutToClose`).
    void closeEditor(RequestEditor* editor);

    /// Points the tab opened for `from` at `to` (after a rename or move).
    void retarget(const QString& collectionDir, const core::ItemPath& from,
                  const core::ItemPath& to);

    /// Records whether `editor`'s edits are not on disk yet; the title does not change (see
    /// `setUnsavedReason` for the mark).
    void setModified(RequestEditor* editor, bool modified);

    /// Recomputes the tab text of `editor` from its method and name.
    void refreshTitle(RequestEditor* editor);

    /// Closes the tabs `scope` selects relative to the tab at `index`, each through the same path
    /// as a click on its close button (a running send is cancelled). For any scope but `This`,
    /// first asks once when the closed tabs include scratch tabs the user typed in; Cancel closes
    /// nothing.
    void closeTabs(CloseScope scope, int index);

    /// Builds the tab context menu for the tab at `index` (Close, Close Others, Close to the Left,
    /// Close to the Right, Close All; entries that would close nothing are disabled). The menu is
    /// owned by this widget.
    QMenu* tabMenu(int index);

    /// True when `editor` is a scratch tab (no collection) the user edited after it was opened.
    /// Loading a history entry does not count.
    [[nodiscard]] bool isTypedScratch(RequestEditor* editor) const;

    /// Replaces the "close typed scratch tabs?" question with `confirm` (given the number of such
    /// tabs, returns true to go on); for tests. `nullptr` restores the question.
    void setCloseConfirmForTesting(std::function<bool(int typedScratchCount)> confirm);

  signals:
    /// The current tab changed (nullptr only while the last tab is being replaced).
    void currentEditorChanged(mr::ui::RequestEditor* editor);
    /// The user edited the request in `editor` (forwarded `RequestEditor::edited`).
    void edited(mr::ui::RequestEditor* editor);
    /// `editor` is about to be destroyed because its tab was closed.
    void aboutToClose(mr::ui::RequestEditor* editor);
    /// An editor emitted a status message.
    void statusMessage(QString message);
    /// An editor started or finished a request.
    void busyChanged(mr::ui::RequestEditor* editor, bool busy);
    /// A tab was opened for `editor` (its collection and path are known by now).
    void editorAdded(mr::ui::RequestEditor* editor);

  protected:
    /// Closes a tab on middle-click on the tab bar.
    bool eventFilter(QObject* watched, QEvent* event) override;
    /// Opens a scratch tab when the last tab went away, however it was removed.
    void tabRemoved(int index) override;

  private:
    struct TabInfo {
        QString collectionDir;
        core::ItemPath path;
        bool modified = false;
        bool typed = false;      ///< The user edited the request after the tab was opened.
        QString unsavedReason{}; ///< Set by `setUnsavedReason`.
    };

    RequestEditor* addEditor(const core::RequestItem& item, const TabInfo& info);
    void closeTabAt(int index);
    void cycle(int step);
    void installTabBar();

    std::function<bool(int)> closeConfirm_;
    QHash<RequestEditor*, TabInfo> infos_;
    std::function<SendContext(RequestEditor*)> sendContext_;
    std::function<std::optional<core::VariableSource>(RequestEditor*, std::string_view)> describer_;
    std::function<std::vector<core::NamedVariable>(RequestEditor*)> lister_;
};

} // namespace mr::ui
