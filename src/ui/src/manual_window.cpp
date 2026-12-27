#include "manual_window.h"

#include "manual_library.h"
#include "oauth2_login.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QEvent>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMargins>
#include <QMetaType>
#include <QObject>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QScrollBar>
#include <QShortcut>
#include <QSizeF>
#include <QSplitter>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextImageFormat>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QVariant>
#include <QWidget>
#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

const QString kIndexPage = QStringLiteral("index.md");

/// The window that owns a manual opened from `from`: the root window (the one with no parent)
/// above it, or null when there is none or it is a popup, modal or deleted on close.
QWidget* rootOwner(QWidget* from) {
    if (from == nullptr) {
        return nullptr;
    }
    QWidget* root = from->window();
    while (root->parentWidget() != nullptr) {
        root = root->parentWidget()->window();
    }
    if (root->windowType() == Qt::Popup || root->windowModality() != Qt::NonModal ||
        root->testAttribute(Qt::WA_DeleteOnClose)) {
        return nullptr;
    }
    return root;
}
/// True when `widget` is `owner` or has it among its parents, across windows (unlike
/// `QWidget::isAncestorOf`, which stops at a window).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the widget, then its would-be owner
bool ownedBy(const QWidget* widget, const QWidget* owner) {
    for (const QWidget* w = widget; w != nullptr; w = w->parentWidget()) {
        if (w == owner) {
            return true;
        }
    }
    return false;
}

const char* const kTopicPage = "mrHelpPage";
const char* const kTopicAnchor = "mrHelpAnchor";
constexpr int kPathRole = Qt::UserRole;
constexpr int kAnchorRole = Qt::UserRole + 1;
constexpr int kDefaultWidth = 960;
constexpr int kDefaultHeight = 680;

/// The refusal for a link that is neither a bundled page nor http(s).
const QString kRefusedLink = QStringLiteral("This link cannot be opened from the manual");
/// The message for a relative link to a page that is not bundled.
const QString kMissingPage = QStringLiteral("This page is not in the in-app manual");
/// The single row of a search without hits.
const QString kNoResults = QStringLiteral("No results");

QPointer<ManualWindow>& manualInstance() {
    static QPointer<ManualWindow> instance;
    return instance;
}

/// The document of the manual page: resources come only from the browser's `loadResource`; the
/// stock fallback (reading local files and `data:` URLs) never runs. Loaded images are kept.
class ManualDocument : public QTextDocument {
  public:
    explicit ManualDocument(detail::ManualBrowser* browser)
        : QTextDocument(browser), browser_(browser) {
        documentLayout()->registerHandler(QTextFormat::ImageObject,
                                          new detail::ManualImageHandler(this));
    }

  protected:
    QVariant loadResource(int type, const QUrl& name) override {
        QVariant resource = browser_->loadResource(type, name);
        if (resource.isValid()) {
            addResource(type, name, resource);
        }
        return resource;
    }

  private:
    detail::ManualBrowser* browser_;
};

/// See `detail::setScreenAreaForTesting`.
std::optional<QRect>& screenAreaForTesting() {
    static std::optional<QRect> area;
    return area;
}

/// See `detail::setImageAltFromFormat`.
bool& imageAltFromFormat() {
    static bool use = true;
    return use;
}

/// The text shown instead of an image that is not bundled: its alt text, else `[image]`. Qt 6.8
/// and newer keep the alt text in the formats (`formatAlt`); before that it comes from the page's
/// Markdown (`written`, the `ManualImage::alt` of that image).
QString imageStandIn(const QString& formatAlt, const QString& written) {
    QString alt = imageAltFromFormat() ? formatAlt.trimmed() : QString();
    if (alt.isEmpty()) {
        alt = written.trimmed();
    }
    return alt.isEmpty() ? QStringLiteral("[image]") : alt;
}

/// Replaces every image of `document` that `bundled` refuses by its stand-in text (italic, still
/// a link when the image was one). Qt's image handler would otherwise read a local file itself
/// when `loadResource` gives nothing. `images` are the page's images in order (the library
/// rendered the same Markdown), for their alt text.
template <class Bundled>
void replaceForeignImages(QTextDocument* document, const std::vector<detail::ManualImage>& images,
                          Bundled bundled) {
    struct Foreign {
        int position;
        int length;
        QTextCharFormat format;
        QString text;
    };
    std::vector<Foreign> foreign;
    const std::vector<detail::ImageRun> runs = detail::imageRuns(*document);
    for (std::size_t i = 0; i < runs.size(); ++i) {
        const detail::ImageRun& run = runs[i];
        const QString name = run.format.name();
        if (bundled(name)) {
            continue;
        }
        const QString written =
            i < images.size() && images[i].source == name ? images[i].alt : QString();
        QTextCharFormat plain;
        plain.setFontItalic(true);
        if (run.format.isAnchor()) {
            plain.setAnchor(true);
            plain.setAnchorHref(run.format.anchorHref());
        }
        foreign.push_back({run.position, run.length, plain, imageStandIn(run.formatAlt, written)});
    }
    QTextCursor cursor(document);
    for (auto it = foreign.rbegin(); it != foreign.rend(); ++it) {
        cursor.setPosition(it->position);
        cursor.setPosition(it->position + it->length, QTextCursor::KeepAnchor);
        cursor.insertText(it->text, it->format);
    }
}

/// The app-wide F1 key: context help from the focused widget, in every window.
class HelpKeyFilter : public QObject {
  public:
    using QObject::QObject;

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        const QEvent::Type type = event->type();
        if (type != QEvent::KeyPress && type != QEvent::ShortcutOverride) {
            return false;
        }
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() != Qt::Key_F1 ||
            (key->modifiers() & ~Qt::KeypadModifier) != Qt::NoModifier ||
            !watched->isWidgetType()) {
            return false;
        }
        if (type == QEvent::ShortcutOverride) {
            // Claim F1 so no shortcut takes it; the key press then comes here.
            event->accept();
            return true;
        }
        if (!key->isAutoRepeat()) {
            auto* widget = static_cast<QWidget*>(watched);
            QString page = kIndexPage;
            QString anchor;
            for (QWidget* w = widget; w != nullptr; w = w->parentWidget()) {
                if (auto* manual = qobject_cast<ManualWindow*>(w)) {
                    // F1 in the manual: it is the help already; keep the page.
                    manual->raise();
                    manual->activateWindow();
                    return true;
                }
                const QString topic = w->property(kTopicPage).toString();
                if (!topic.isEmpty()) {
                    page = topic;
                    anchor = w->property(kTopicAnchor).toString();
                    break;
                }
            }
            ManualWindow::show(widget, page, anchor);
        }
        return true;
    }
};

} // namespace

namespace detail {

namespace {

/// The image `format` names, from `doc`'s resources only (a null image when there is none).
QImage resourceImage(QTextDocument* doc, const QTextFormat& format) {
    const QVariant data =
        doc->resource(QTextDocument::ImageResource, QUrl(format.toImageFormat().name()));
    return data.userType() == QMetaType::QImage ? qvariant_cast<QImage>(data) : QImage();
}

} // namespace

QSizeF ManualImageHandler::intrinsicSize(QTextDocument* doc, int posInDocument,
                                         const QTextFormat& format) {
    Q_UNUSED(posInDocument);
    const QImage image = resourceImage(doc, format);
    if (image.isNull()) {
        return {};
    }
    const QTextImageFormat imageFormat = format.toImageFormat();
    QSizeF size = image.deviceIndependentSize();
    const bool hasWidth = imageFormat.hasProperty(QTextFormat::ImageWidth);
    const bool hasHeight = imageFormat.hasProperty(QTextFormat::ImageHeight);
    if (hasWidth && hasHeight) {
        size = QSizeF(imageFormat.width(), imageFormat.height());
    } else if (hasWidth && size.width() > 0) {
        size = QSizeF(imageFormat.width(), size.height() * imageFormat.width() / size.width());
    } else if (hasHeight && size.height() > 0) {
        size = QSizeF(size.width() * imageFormat.height() / size.height(), imageFormat.height());
    }
    return size;
}

void ManualImageHandler::drawObject(QPainter* painter, const QRectF& rect, QTextDocument* doc,
                                    int posInDocument, const QTextFormat& format) {
    Q_UNUSED(posInDocument);
    const QImage image = resourceImage(doc, format);
    if (!image.isNull()) {
        painter->drawImage(rect, image);
    }
}

ManualBrowser::ManualBrowser(const ManualLibrary& library, QWidget* parent)
    : QTextBrowser(parent), library_(library) {
    setDocument(new ManualDocument(this));
    document()->setUndoRedoEnabled(false);
    setOpenLinks(false);
    setOpenExternalLinks(false);
}

void ManualBrowser::setCurrentPage(const QString& path) { currentPage_ = path; }

QVariant ManualBrowser::loadResource(int type, const QUrl& name) {
    requests_.push_back(name);
    if (type != QTextDocument::ImageResource) {
        return {};
    }
    const QString path = library_.imagePath(currentPage_, name.toString());
    if (path.isEmpty()) {
        return {};
    }
    QImage image(path);
    if (image.isNull()) {
        return {};
    }
    return image;
}

const std::vector<QUrl>& ManualBrowser::resourceRequests() const { return requests_; }

void setImageAltFromFormat(bool use) { imageAltFromFormat() = use; }

std::optional<QRect> placeAside(const QRect& manual, const QRect& modal, const QRect& screen) {
    if (!manual.intersects(modal)) {
        return manual;
    }
    // Beside: the band left or right of the dialog, full screen height.
    const int leftRoom = modal.left() - screen.left();
    const int rightRoom = screen.right() - modal.right();
    const bool right = rightRoom > leftRoom;
    const int width = std::min(manual.width(), right ? rightRoom : leftRoom);
    if (width >= std::min(manual.width(), kMinAsideWidth)) {
        const int height = std::min(manual.height(), screen.height());
        const int top = std::clamp(manual.top(), screen.top(), screen.bottom() - height + 1);
        return QRect(right ? modal.right() + 1 : modal.left() - width, top, width, height);
    }
    // Else the band above or below it, full screen width.
    const int topRoom = modal.top() - screen.top();
    const int bottomRoom = screen.bottom() - modal.bottom();
    const bool below = bottomRoom > topRoom;
    const int height = std::min(manual.height(), below ? bottomRoom : topRoom);
    if (height >= std::min(manual.height(), kMinAsideHeight)) {
        const int bandWidth = std::min(manual.width(), screen.width());
        const int left = std::clamp(manual.left(), screen.left(), screen.right() - bandWidth + 1);
        return QRect(left, below ? modal.bottom() + 1 : modal.top() - height, bandWidth, height);
    }
    return std::nullopt;
}

void setScreenAreaForTesting(std::optional<QRect> area) { screenAreaForTesting() = area; }

} // namespace detail

ManualWindow::ManualWindow(const detail::ManualLibrary& library, QWidget* parent)
    : QWidget(parent, Qt::Window), library_(library), page_(new detail::ManualBrowser(library)),
      contents_(new QTreeWidget), back_(new QToolButton), forward_(new QToolButton),
      search_(new QLineEdit), results_(new QListWidget), status_(new QLabel),
      searchTimer_(new QTimer(this)) {
    setObjectName("manualWindow");
    setWindowTitle("Millenium Requester Manual");
    resize(kDefaultWidth, kDefaultHeight);

    page_->setObjectName("manualPage");
    contents_->setObjectName("manualContents");
    contents_->setHeaderHidden(true);
    back_->setObjectName("manualBack");
    back_->setText("Back");
    back_->setArrowType(Qt::LeftArrow);
    back_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    forward_->setObjectName("manualForward");
    forward_->setText("Forward");
    forward_->setArrowType(Qt::RightArrow);
    forward_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    search_->setObjectName("manualSearch");
    search_->setPlaceholderText("Search the manual");
    search_->setClearButtonEnabled(true);
    results_->setObjectName("manualResults");
    results_->setWordWrap(true);
    results_->hide();
    status_->setObjectName("manualStatus");
    status_->setWordWrap(true);
    searchTimer_->setSingleShot(true);
    searchTimer_->setInterval(kSearchDelayMs);

    for (const auto& manualPage : library_.pages()) {
        auto* item = new QTreeWidgetItem(contents_, {manualPage.title});
        item->setData(0, kPathRole, manualPage.path);
        for (const auto& heading : manualPage.headings) {
            if (heading.level == 2) {
                auto* child = new QTreeWidgetItem(item, {heading.text});
                child->setData(0, kPathRole, manualPage.path);
                child->setData(0, kAnchorRole, heading.anchor);
            }
        }
    }

    auto* bar = new QHBoxLayout;
    bar->addWidget(back_);
    bar->addWidget(forward_);
    bar->addWidget(search_, 1);

    auto* side = new QWidget;
    auto* sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(0, 0, 0, 0);
    sideLayout->addWidget(results_, 1);
    sideLayout->addWidget(contents_, 2);

    auto* splitter = new QSplitter(Qt::Horizontal);
    splitter->addWidget(side);
    splitter->addWidget(page_);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 3);

    auto* layout = new QVBoxLayout(this);
    layout->addLayout(bar);
    layout->addWidget(splitter, 1);
    layout->addWidget(status_);

    // Alt+Left / Alt+Right (Cmd+[ / Cmd+] on macOS), anywhere in this window.
    new QShortcut(QKeySequence::Back, this, [this] { goBack(); });
    new QShortcut(QKeySequence::Forward, this, [this] { goForward(); });
    connect(back_, &QToolButton::clicked, this, [this] { goBack(); });
    connect(forward_, &QToolButton::clicked, this, [this] { goForward(); });
    connect(page_, &QTextBrowser::anchorClicked, this,
            [this](const QUrl& url) { onLinkClicked(url); });
    connect(search_, &QLineEdit::textChanged, this,
            [this](const QString& text) { onSearchEdited(text); });
    connect(search_, &QLineEdit::returnPressed, this, [this] {
        searchTimer_->stop();
        runSearch();
    });
    connect(searchTimer_, &QTimer::timeout, this, [this] { runSearch(); });
    connect(results_, &QListWidget::itemClicked, this,
            [this](QListWidgetItem* item) { openHit(results_->row(item)); });
    connect(results_, &QListWidget::itemActivated, this,
            [this](QListWidgetItem* item) { openHit(results_->row(item)); });
    const auto openItem = [this](QTreeWidgetItem* item) {
        showPage(item->data(0, kPathRole).toString(), item->data(0, kAnchorRole).toString());
    };
    connect(contents_, &QTreeWidget::itemClicked, this, openItem);
    connect(contents_, &QTreeWidget::itemActivated, this, openItem);
    updateButtons();
}

ManualWindow* ManualWindow::show(QWidget* from, const QString& path, const QString& anchor) {
    QWidget* modal = QApplication::activeModalWidget();
    QPointer<ManualWindow>& instance = manualInstance();
    if (instance == nullptr) {
        // Owned by the root window, so the manual outlives a dialog, a popup menu or a window
        // deleted on close (the runner).
        QWidget* owner = rootOwner(from);
        instance = new ManualWindow(detail::ManualLibrary::instance(), owner);
        if (owner == nullptr) {
            instance->setAttribute(Qt::WA_DeleteOnClose);
        }
        // Follow every modal widget shown from now on (see `eventFilter`).
        qApp->installEventFilter(instance);
    }
    if (modal != nullptr && modal != instance && instance->parentWidget() != modal &&
        !ownedBy(modal, instance)) {
        instance->followModal(modal, true);
    }
    // Shown first, so the page is laid out at its real size before it scrolls to the anchor.
    instance->QWidget::show();
    instance->showPage(path, anchor);
    instance->raise();
    instance->activateWindow();
    return instance;
}

ManualWindow* ManualWindow::current() { return manualInstance(); }

QMargins ManualWindow::frameMargins() const {
    const QRect frame = frameGeometry();
    const QRect inner = geometry();
    return {inner.left() - frame.left(), inner.top() - frame.top(), frame.right() - inner.right(),
            frame.bottom() - inner.bottom()};
}

std::optional<QRect> ManualWindow::asideFrame(const QWidget* modal) const {
    QRect modalFrame = modal->frameGeometry();
    if (modalFrame == modal->geometry()) {
        // Not mapped yet, so its frame is not known: take it to be as wide as the manual's.
        modalFrame = modalFrame.marginsAdded(frameMargins());
    }
    QRect screen;
    if (const std::optional<QRect>& area = screenAreaForTesting(); area.has_value()) {
        screen = *area;
    } else if (const QScreen* on = modal->screen(); on != nullptr) {
        screen = on->availableGeometry();
    }
    return detail::placeAside(frameGeometry(), modalFrame, screen);
}

void ManualWindow::followModal(QWidget* modal, bool asked) {
    const std::optional<QRect> frame = asideFrame(modal);
    if (!frame.has_value() && !asked) {
        return; // No room beside it: stay behind (blocked) rather than cover the dialog.
    }
    moveUnder(modal, frame);
}

void ManualWindow::moveUnder(QWidget* owner, const std::optional<QRect>& aside,
                             const std::optional<Placement>& back) {
    const bool modal = owner != nullptr && owner->windowModality() != Qt::NonModal;
    if (modal && modalOwner_ == nullptr) {
        // Leaving the window that owns it for the first modal widget: come back here later.
        home_ = parentWidget();
        homeIsNone_ = parentWidget() == nullptr;
    }
    const QRect geometry = this->geometry();
    const QMargins margins = frameMargins();
    const bool stepsAside = aside.has_value() && *aside != frameGeometry();
    const Qt::WindowStates state = windowState();
    const bool visible = isVisible();
    if (modalOwner_ != nullptr) {
        modalOwner_->removeEventFilter(this);
    }
    disconnect(ownerDestroyed_);
    modalOwner_ = nullptr;
    setParent(owner, Qt::Window);
    if (stepsAside) {
        // Placed before it is shown again, so it never shows at the old place over the dialog.
        if (!asideFrom_.has_value()) {
            asideFrom_ = Placement{.geometry = geometry, .state = state};
        }
        setWindowState(state & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
        setGeometry(aside->marginsRemoved(margins));
    } else if (back.has_value()) {
        // Home again: at the place it had before, before it is shown again.
        setWindowState(back->state & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
        setGeometry(back->geometry);
        setWindowState(back->state);
    } else {
        setGeometry(geometry);
        setWindowState(state);
    }
    if (owner == nullptr) {
        setAttribute(Qt::WA_DeleteOnClose);
    }
    if (visible) {
        QWidget::show();
    }
    // Back out when the modal widget is hidden (a dialog finishing) or destroyed, so the manual
    // outlives it.
    if (modal) {
        modalOwner_ = owner;
        owner->installEventFilter(this);
        ownerDestroyed_ = connect(owner, &QObject::destroyed, this, [this] { returnFromOwner(); });
    }
}

void ManualWindow::returnFromOwner() {
    QWidget* owner = parentWidget();
    if (owner == nullptr || owner != modalOwner_) {
        return;
    }
    // Under the next modal widget up when there is one (nested dialogs) and there is room beside
    // it; else back under the window that owned it before the first modal widget, where it was
    // (blocked behind that dialog rather than covering it).
    QWidget* above = owner->parentWidget() != nullptr ? owner->parentWidget()->window() : nullptr;
    if (above != nullptr && above->windowModality() != Qt::NonModal) {
        if (const std::optional<QRect> frame = asideFrame(above); frame.has_value()) {
            moveUnder(above, frame);
            return;
        }
    }
    QWidget* home = nullptr;
    if (!homeIsNone_) {
        home = home_ != nullptr ? home_.data() : rootOwner(above);
    }
    const std::optional<Placement> back = std::exchange(asideFrom_, std::nullopt);
    moveUnder(home, std::nullopt, back);
    // Going home re-shows the manual as a window of its own, which Windows and X11 put on top,
    // above a dialog that is still open (the outer one of nested dialogs): raise that dialog
    // again so the manual does not cover it.
    if (QWidget* open = QApplication::activeModalWidget();
        open != nullptr && open != this && isVisible()) {
        open->raise();
        open->activateWindow();
    }
}

bool ManualWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Show && watched->isWidgetType() && isVisible()) {
        // A modal widget opening while the manual is shown: move under it once now, so the
        // manual is not blocked (no F1 needed and no reparenting on every focus change).
        auto* widget = static_cast<QWidget*>(watched);
        if (widget->isWindow() && widget->windowModality() != Qt::NonModal &&
            widget->windowType() != Qt::Popup && parentWidget() != widget &&
            !ownedBy(widget, this)) {
            followModal(widget, false);
        }
        return QWidget::eventFilter(watched, event);
    }
    if (watched == modalOwner_ && event->type() == QEvent::Hide && !event->spontaneous()) {
        returnFromOwner();
    }
    return QWidget::eventFilter(watched, event);
}

void ManualWindow::showPage(const QString& path, const QString& anchor) {
    navigate({.page = path, .anchor = anchor});
}

QString ManualWindow::currentPage() const {
    return history_.empty() ? QString() : history_[index_].page;
}

QString ManualWindow::currentAnchor() const {
    return history_.empty() ? QString() : history_[index_].anchor;
}

bool ManualWindow::navigate(const Location& location) {
    if (library_.page(location.page) == nullptr) {
        status_->setText(kMissingPage);
        return false;
    }
    status_->clear();
    if (history_.empty() || history_[index_] != location) {
        if (!history_.empty()) {
            history_.erase(history_.begin() + static_cast<std::ptrdiff_t>(index_) + 1,
                           history_.end());
        }
        history_.push_back(location);
        index_ = history_.size() - 1;
    }
    render(location);
    return true;
}

void ManualWindow::render(const Location& location) {
    if (shownPage_ != location.page) {
        const detail::ManualPage* manualPage = library_.page(location.page);
        page_->setCurrentPage(location.page);
        page_->document()->setMarkdown(manualPage != nullptr ? manualPage->markdown : QString(),
                                       QTextDocument::MarkdownDialectGitHub);
        static const std::vector<detail::ManualImage> none;
        replaceForeignImages(page_->document(), manualPage != nullptr ? manualPage->images : none,
                             [this, &location](const QString& name) {
                                 return !library_.imagePath(location.page, name).isEmpty();
                             });
        shownPage_ = location.page;
    }
    scrollToAnchor(location.anchor);
    syncContents();
    updateButtons();
}

void ManualWindow::scrollToAnchor(const QString& anchor) {
    // Qt Markdown keeps no heading anchors: find the heading by its place among the page's
    // headings (the library numbered them from the same rendering).
    const detail::ManualPage* manualPage = library_.page(shownPage_);
    int wanted = -1;
    if (manualPage != nullptr && !anchor.isEmpty()) {
        for (std::size_t i = 0; i < manualPage->headings.size(); ++i) {
            if (manualPage->headings[i].anchor == anchor) {
                wanted = static_cast<int>(i);
                break;
            }
        }
    }
    QTextBlock target = page_->document()->begin();
    if (wanted >= 0) {
        int seen = -1;
        for (QTextBlock block = page_->document()->begin(); block.isValid(); block = block.next()) {
            if (block.blockFormat().headingLevel() > 0 && ++seen == wanted) {
                target = block;
                break;
            }
        }
    }
    page_->setTextCursor(QTextCursor(target));
    const auto top =
        static_cast<int>(page_->document()->documentLayout()->blockBoundingRect(target).top());
    page_->verticalScrollBar()->setValue(top);
}

void ManualWindow::goBack() {
    if (index_ > 0) {
        --index_;
        status_->clear();
        render(history_[index_]);
    }
}

void ManualWindow::goForward() {
    if (index_ + 1 < history_.size()) {
        ++index_;
        status_->clear();
        render(history_[index_]);
    }
}

void ManualWindow::onLinkClicked(const QUrl& url) {
    const detail::ManualLink link = library_.resolve(currentPage(), url);
    switch (link.kind) {
    case detail::ManualLink::Kind::Page:
        navigate({.page = link.page, .anchor = link.anchor});
        break;
    case detail::ManualLink::Kind::External:
        if (openUrl(link.url)) {
            status_->clear();
        } else {
            status_->setText(QString::fromLatin1(detail::kBrowserNotOpened));
        }
        break;
    case detail::ManualLink::Kind::Refused:
        status_->setText(kRefusedLink);
        break;
    case detail::ManualLink::Kind::Missing:
        status_->setText(kMissingPage);
        break;
    }
}

void ManualWindow::onSearchEdited(const QString& text) {
    if (text.trimmed().isEmpty()) {
        searchTimer_->stop();
        hits_.clear();
        hitQuery_.clear();
        results_->clear();
        results_->hide();
        return;
    }
    searchTimer_->start();
}

void ManualWindow::runSearch() {
    hitQuery_ = search_->text().trimmed();
    hits_ = library_.search(hitQuery_);
    results_->clear();
    if (hitQuery_.isEmpty()) {
        results_->hide();
        return;
    }
    if (hits_.empty()) {
        auto* item = new QListWidgetItem(kNoResults, results_);
        item->setFlags(Qt::NoItemFlags);
    }
    for (const auto& hit : hits_) {
        const detail::ManualPage* manualPage = library_.page(hit.page);
        const QString title = manualPage != nullptr ? manualPage->title : hit.page;
        const QString where =
            hit.heading == title ? title : title + QStringLiteral(" › ") + hit.heading;
        auto* item = new QListWidgetItem(where + QLatin1Char('\n') + hit.snippet, results_);
        item->setData(kPathRole, hit.page);
        item->setData(kAnchorRole, hit.anchor);
    }
    results_->show();
}

void ManualWindow::openHit(int row) {
    if (row < 0 || static_cast<std::size_t>(row) >= hits_.size()) {
        return;
    }
    const detail::ManualHit hit = hits_[static_cast<std::size_t>(row)];
    // Which match under that heading it is: the library counts them in the same order. A match
    // across two blocks is not one the page's find sees.
    int nth = 0;
    for (int i = 0; i < row; ++i) {
        const auto& earlier = hits_[static_cast<std::size_t>(i)];
        if (earlier.page == hit.page && earlier.anchor == hit.anchor && !earlier.acrossBlocks) {
            ++nth;
        }
    }
    if (!navigate({.page = hit.page, .anchor = hit.anchor}) || hit.acrossBlocks) {
        return; // Across two blocks: stay at the heading.
    }
    QTextCursor cursor = page_->textCursor();
    for (int i = 0; i <= nth; ++i) {
        const QTextCursor next = page_->document()->find(hitQuery_, cursor);
        if (next.isNull()) {
            return; // Not found as rendered (e.g. across a line break): stay at the heading.
        }
        cursor = next;
    }
    page_->setTextCursor(cursor);
    page_->ensureCursorVisible();
}

void ManualWindow::syncContents() {
    const QString path = currentPage();
    const QString anchor = currentAnchor();
    for (int i = 0; i < contents_->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = contents_->topLevelItem(i);
        if (item->data(0, kPathRole).toString() != path) {
            continue;
        }
        QTreeWidgetItem* chosen = item;
        for (int c = 0; c < item->childCount(); ++c) {
            if (!anchor.isEmpty() && item->child(c)->data(0, kAnchorRole).toString() == anchor) {
                chosen = item->child(c);
            }
        }
        contents_->setCurrentItem(chosen);
        contents_->scrollToItem(chosen);
        return;
    }
}

void ManualWindow::updateButtons() {
    back_->setEnabled(!history_.empty() && index_ > 0);
    forward_->setEnabled(index_ + 1 < history_.size());
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a page, then the anchor in it
void setHelpTopic(QWidget* widget, const QString& page, const QString& anchor) {
    widget->setProperty(kTopicPage, page);
    widget->setProperty(kTopicAnchor, anchor);
}

void installHelpKey() {
    static QPointer<HelpKeyFilter> filter;
    if (filter == nullptr && qApp != nullptr) {
        filter = new HelpKeyFilter(qApp);
        qApp->installEventFilter(filter);
    }
}

} // namespace mr::ui
