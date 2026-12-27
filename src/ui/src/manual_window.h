/// @file
/// Internal: the manual window (contents, search, Back/Forward, the page), F1 context help and the
/// help topics of widgets.
#pragma once

#include "manual_library.h"

#include <QMargins>
#include <QMetaObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QTextBrowser>
#include <QTextObjectInterface>
#include <QUrl>
#include <QWidget>
#include <cstddef>
#include <optional>
#include <vector>

class QLabel;
class QLineEdit;
class QListWidget;
class QTimer;
class QToolButton;
class QTreeWidget;

namespace mr::ui {

namespace detail {

/// Draws the images of a manual page from the document's resources only. It stands in for Qt's
/// image handler, which reads a local file itself when no resource is found.
class ManualImageHandler : public QObject, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
  public:
    using QObject::QObject;

    /// The image's size (its width and height attributes when given), or empty when the document
    /// has no such image.
    QSizeF intrinsicSize(QTextDocument* doc, int posInDocument, const QTextFormat& format) override;

    /// Draws the image into `rect`; nothing when the document has no such image.
    void drawObject(QPainter* painter, const QRectF& rect, QTextDocument* doc, int posInDocument,
                    const QTextFormat& format) override;
};

/// The page view of the manual window: a `QTextBrowser` that follows no link itself and loads
/// only bundled images. Its document never reads a file or URL on its own either.
class ManualBrowser : public QTextBrowser {
    Q_OBJECT
  public:
    /// A page view over `library` (must outlive it); links are reported, never followed.
    explicit ManualBrowser(const ManualLibrary& library, QWidget* parent = nullptr);

    /// Sets the page whose relative image paths `loadResource` resolves.
    void setCurrentPage(const QString& path);

    /// An image (`QImage`) when `name` is a bundled image of the current page
    /// (`ManualLibrary::imagePath`); for anything else (a remote or local URL, a page, a style
    /// sheet) an empty `QVariant`, so the alt text shows. Every call is recorded.
    QVariant loadResource(int type, const QUrl& name) override;

    /// Every URL `loadResource` was asked for, in order (for tests).
    [[nodiscard]] const std::vector<QUrl>& resourceRequests() const;

  private:
    const ManualLibrary& library_;
    QString currentPage_;
    std::vector<QUrl> requests_;
};

/// Test seam: whether the stand-in of a refused image may take the alt text Qt keeps in the text
/// format (Qt 6.8 and newer; the default, true). False takes the path of Qt 6.5 to 6.7, where the
/// format has none: the alt text written in the page's Markdown (`ManualPage::images`).
void setImageAltFromFormat(bool use);

/// The narrowest the manual is made to stay beside a modal dialog (`placeAside`).
inline constexpr int kMinAsideWidth = 360;

/// The lowest the manual is made to stay above or below a modal dialog (`placeAside`).
inline constexpr int kMinAsideHeight = 240;

/// Where the manual's frame `manual` goes so that it leaves the modal dialog's frame `modal`
/// uncovered, within the available screen area `screen`. Unchanged when they do not overlap. Else
/// beside the dialog, on the side (left or right) with more room, narrowed to that room when the
/// manual is wider (not below `kMinAsideWidth`); else in the larger band above or below the
/// dialog, shortened to it (not below `kMinAsideHeight`). Null when there is no such place.
std::optional<QRect> placeAside(const QRect& manual, const QRect& modal, const QRect& screen);

/// Test seam: the available screen area `placeAside` is given instead of the modal dialog's
/// screen (null: the real one).
void setScreenAreaForTesting(std::optional<QRect> area);

} // namespace detail

/// The manual window (`manualWindow`, `Millenium Requester Manual`): a top-level, non-modal
/// window with the contents (`manualContents`: pages, then their `##` headings), the search field
/// (`manualSearch`; results in `manualResults` 250 ms after typing stops, `No results` when there
/// are none), Back and Forward (`manualBack`, `manualForward`), the page (`manualPage`) and a
/// message line (`manualStatus`). Back and Forward also have the standard keys
/// (`QKeySequence::Back` / `Forward`: Alt+Left / Alt+Right, Cmd+[ / Cmd+] on macOS) in this window.
///
/// A click on a link to a bundled page opens it (a history entry); an http(s) link opens in the
/// system browser (`openUrl`; `Could not open the browser` when it fails) and adds no entry; any
/// other link is refused with `This link cannot be opened from the manual`; a relative link to a
/// page that is not bundled shows `This page is not in the in-app manual`.
class ManualWindow : public QWidget {
    Q_OBJECT
  public:
    /// A hidden window over `library` (must outlive it) with no page shown.
    explicit ManualWindow(const detail::ManualLibrary& library, QWidget* parent = nullptr);

    /// The app's manual window (over `ManualLibrary::instance()`), made on first use: shows the
    /// window, opens `path` at `anchor` (a heading anchor; empty for the page start), then raises
    /// and activates it. `from` is the widget asking: the root window above it (the one
    /// with no parent) owns the manual, never a popup menu, a modal widget or a window deleted on
    /// close such as the runner (then the manual is a parentless window, deleted on close). While
    /// a modal widget is open the manual moves under it, so it is not blocked: here, and (once
    /// made) as soon as a modal widget is shown while the manual is shown; when that widget is
    /// hidden or destroyed it moves back under the next modal widget up, else the root window
    /// above it (none: a parentless window, deleted on close), keeping its geometry and window
    /// state.
    static ManualWindow* show(QWidget* from, const QString& path, const QString& anchor = {});

    /// The app's manual window, or null when it was not made yet (or was destroyed).
    static ManualWindow* current();

    /// Shows `path` scrolled to the heading with `anchor` (the page start when empty or not
    /// found) and adds a history entry unless that is what is shown already. An unknown `path`
    /// shows `This page is not in the in-app manual` and changes nothing else.
    void showPage(const QString& path, const QString& anchor = {});

    /// The manual path of the shown page (empty before the first).
    [[nodiscard]] QString currentPage() const;

    /// The anchor the shown page was opened at (empty for the page start).
    [[nodiscard]] QString currentAnchor() const;

    using QWidget::show;

    /// How long after the last keystroke the search runs.
    static constexpr int kSearchDelayMs = 250;

  private:
    /// A place in the manual: a page and an anchor in it.
    struct Location {
        QString page;
        QString anchor;
        bool operator==(const Location&) const = default;
    };

    bool navigate(const Location& location);
    void render(const Location& location);
    void scrollToAnchor(const QString& anchor);
    void goBack();
    void goForward();
    void onLinkClicked(const QUrl& url);
    void onSearchEdited(const QString& text);
    void runSearch();
    void openHit(int row);
    void syncContents();
    void updateButtons();
    /// Where a window is: its geometry and window state (maximized, ...).
    struct Placement {
        QRect geometry;
        Qt::WindowStates state;
    };
    void moveUnder(QWidget* owner, const std::optional<QRect>& aside = std::nullopt,
                   const std::optional<Placement>& back = std::nullopt);
    void returnFromOwner();
    void followModal(QWidget* modal, bool asked);
    [[nodiscard]] std::optional<QRect> asideFrame(const QWidget* modal) const;
    [[nodiscard]] QMargins frameMargins() const;
    bool eventFilter(QObject* watched, QEvent* event) override;

    const detail::ManualLibrary& library_;
    detail::ManualBrowser* page_;
    QTreeWidget* contents_;
    QToolButton* back_;
    QToolButton* forward_;
    QLineEdit* search_;
    QListWidget* results_;
    QLabel* status_;
    QTimer* searchTimer_;
    std::vector<Location> history_;
    std::size_t index_ = 0;
    QString shownPage_;
    std::vector<detail::ManualHit> hits_;
    QString hitQuery_;
    /// The modal widget the window was moved under (watched for its hide), if any.
    QPointer<QWidget> modalOwner_;
    QMetaObject::Connection ownerDestroyed_;
    /// The window that owned it before the first modal widget took it (see `homeIsNone_`).
    QPointer<QWidget> home_;
    /// True when it had no owner then.
    bool homeIsNone_ = false;
    /// Where it was before it stepped aside for a modal widget; restored when it goes home.
    std::optional<Placement> asideFrom_;
};

/// Sets the help topic of `widget`: F1 with the focus in it (or in a child without a topic of
/// its own) opens `page` (a manual path such as `05-auth.md`) at `anchor`.
void setHelpTopic(QWidget* widget, const QString& page, const QString& anchor = {});

/// Installs the app-wide F1 key once (later calls do nothing): F1 anywhere in the app, modal
/// dialogs included, walks from the focused widget up its parents and opens the first help topic
/// found, else `index.md`. F1 inside the manual window only raises it. Needs a `QApplication`.
void installHelpKey();

} // namespace mr::ui
