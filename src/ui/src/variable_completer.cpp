#include "variable_completer.h"

#include "mr/core/environment.h"
#include "mr/core/functions.h"
#include "variable_highlight.h"

#include <QAbstractItemView>
#include <QChar>
#include <QEvent>
#include <QGuiApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLatin1Char>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScreen>
#include <QScrollBar>
#include <QString>
#include <QStyle>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

constexpr int kNameColumn = 0;
constexpr int kScopeColumn = 1;
constexpr int kValueColumn = 2;
/// Item data role (Name column): true on a function row whose function takes arguments.
constexpr int kTakesArgumentsRole = Qt::UserRole + 1;
/// The popup shows at most this many rows before it scrolls.
constexpr int kMaxVisibleRows = 10;
/// The popup is never wider than this many pixels.
constexpr int kMaxPopupWidth = 640;

bool isNameChar(QChar c) {
    const char16_t u = c.unicode();
    return (u >= u'a' && u <= u'z') || (u >= u'A' && u <= u'Z') || (u >= u'0' && u <= u'9') ||
           u == u'_' || u == u':';
}

/// True when `key` types text: printable characters without Ctrl (AltGr, which some systems
/// report as Ctrl+Alt, still types) or Meta, so pastes and shortcuts do not count.
bool isTyping(const QKeyEvent* key) {
    const Qt::KeyboardModifiers mods = key->modifiers();
    if (mods.testFlag(Qt::MetaModifier) ||
        (mods.testFlag(Qt::ControlModifier) && !mods.testFlag(Qt::AltModifier))) {
        return false;
    }
    const QString text = key->text();
    return !text.isEmpty() && std::ranges::all_of(text, [](QChar c) { return c.isPrint(); });
}

/// True for the keys the popup takes while shown: Up, Down, Enter, Return, Tab and Esc without
/// modifiers (the keypad flag is ignored). Modified keys (Ctrl+Return sends, Ctrl+Tab
/// switches tabs, Shift+Tab moves the focus back) are never taken.
bool isPopupKey(const QKeyEvent* key) {
    // The keypad flag is not a modifier here: macOS sets it on every arrow key, and keypad Enter
    // and arrows carry it elsewhere.
    const Qt::KeyboardModifiers mods = key->modifiers() & ~Qt::KeypadModifier;
    switch (key->key()) {
    case Qt::Key_Enter:
    case Qt::Key_Return:
    case Qt::Key_Up:
    case Qt::Key_Down:
    case Qt::Key_Tab:
    case Qt::Key_Escape:
        return mods == Qt::NoModifier;
    default:
        return false;
    }
}

/// True for a modified Enter, Return or Tab (Ctrl+Return sends, Ctrl+Tab switches tabs, Shift+Tab
/// moves the focus back): the popup closes and lets the key do its job.
bool stepsAside(const QKeyEvent* key) {
    const int k = key->key();
    return !isPopupKey(key) &&
           (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Tab || k == Qt::Key_Backtab);
}

/// Ctrl+Space; on macOS also the physical Control key + Space (Qt reports Cmd as Control there).
bool isCtrlSpace(const QKeyEvent* key) {
    if (key->key() != Qt::Key_Space) {
        return false;
    }
#ifdef Q_OS_MACOS
    if (key->modifiers() == Qt::MetaModifier) {
        return true;
    }
#endif
    return key->modifiers() == Qt::ControlModifier;
}

bool selectable(const QTreeWidgetItem* item) {
    return item != nullptr && item->flags().testFlag(Qt::ItemIsEnabled);
}

} // namespace

std::optional<int> completionStart(const QString& textBeforeCursor) {
    // Walk back over the name being typed; the placeholder is unclosed when `{{` comes right
    // before it. Only the tail is looked at, so huge texts cost nothing.
    qsizetype i = textBeforeCursor.size();
    while (i > 0 && isNameChar(textBeforeCursor.at(i - 1))) {
        --i;
    }
    if (i >= 2 && textBeforeCursor.at(i - 1) == u'{' && textBeforeCursor.at(i - 2) == u'{') {
        return static_cast<int>(i);
    }
    return std::nullopt;
}

std::vector<core::NamedVariable> filterCompletions(const std::vector<core::NamedVariable>& all,
                                                   const QString& typed) {
    const std::string needle = typed.toLower().toStdString();
    std::vector<core::NamedVariable> starts;
    std::vector<core::NamedVariable> contains;
    for (const core::NamedVariable& v : all) {
        std::string lower = v.name;
        std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
            return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        });
        const std::size_t at = lower.find(needle);
        if (at == 0) {
            starts.push_back(v);
        } else if (at != std::string::npos) {
            contains.push_back(v);
        }
    }
    const auto byName = [](const core::NamedVariable& a, const core::NamedVariable& b) {
        return QString::fromStdString(a.name).compare(QString::fromStdString(b.name),
                                                      Qt::CaseInsensitive) < 0;
    };
    std::ranges::stable_sort(starts, byName);
    std::ranges::stable_sort(contains, byName);
    starts.insert(starts.end(), contains.begin(), contains.end());
    return starts;
}

std::vector<core::FunctionInfo> filterFunctionCompletions(const QString& typed) {
    if (!typed.isEmpty() && !(typed.at(0) >= u'A' && typed.at(0) <= u'Z')) {
        return {};
    }
    std::vector<core::FunctionInfo> starts;
    std::vector<core::FunctionInfo> contains;
    for (const core::FunctionInfo& f : core::functionList()) {
        const qsizetype at = QString::fromStdString(f.name).indexOf(typed, 0, Qt::CaseInsensitive);
        if (at == 0) {
            starts.push_back(f);
        } else if (at > 0) {
            contains.push_back(f);
        }
    }
    starts.insert(starts.end(), contains.begin(), contains.end());
    return starts;
}

QString completionInsertion(const QString& name, const QString& textAfterCursor) {
    return textAfterCursor.startsWith(QStringLiteral("}}")) ? name : name + QStringLiteral("}}");
}

QString completionPreview(const core::VariableSource& source, bool masked) {
    if (isMissingSecret(source)) {
        return QString::fromUtf8(kNoValuePreview);
    }
    if (source.secret || masked) {
        return QString::fromUtf8(kMaskedPreview);
    }
    const QString value = QString::fromStdString(source.value);
    const qsizetype newline = value.indexOf(u'\n');
    QString line = newline < 0 ? value : value.left(newline);
    bool cut = newline >= 0;
    if (line.endsWith(u'\r')) {
        line.chop(1);
    }
    if (line.size() > kMaxPreviewChars) {
        line.truncate(kMaxPreviewChars);
        cut = true;
    }
    return cut ? line + QStringLiteral("…") : line;
}

VariableCompleter::VariableCompleter(QWidget* field, VariableLister lister,
                                     std::function<bool()> masked)
    : QObject(field), field_(field), lister_(std::move(lister)), masked_(std::move(masked)),
      popup_(new QTreeWidget(field)) {
    // A tool tip window: it never takes the focus or grabs the keyboard or the mouse, so typing
    // keeps going to the field (a Qt::Popup would grab both and need every key forwarded back).
    popup_->setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    popup_->setAttribute(Qt::WA_ShowWithoutActivating);
    popup_->setObjectName("variableCompletions");
    popup_->setFocusPolicy(Qt::NoFocus);
    popup_->viewport()->setFocusPolicy(Qt::NoFocus);
    popup_->setColumnCount(3);
    popup_->setHeaderLabels({"Name", "Scope", "Value"});
    popup_->setRootIsDecorated(false);
    popup_->setUniformRowHeights(true);
    popup_->setSelectionMode(QAbstractItemView::SingleSelection);
    popup_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    popup_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    popup_->header()->setStretchLastSection(true);
    popup_->hide();
    connect(popup_, &QTreeWidget::itemClicked, this,
            [this](QTreeWidgetItem* item) { accept(item); });
    field_->installEventFilter(this);
}

VariableCompleter::VariableCompleter(QLineEdit* edit, VariableLister lister,
                                     std::function<bool()> masked)
    : VariableCompleter(static_cast<QWidget*>(edit), std::move(lister), std::move(masked)) {
    line_ = edit;
    connect(edit, &QLineEdit::textChanged, this, &VariableCompleter::onTextChanged);
    connect(edit, &QLineEdit::cursorPositionChanged, this, [this] {
        if (active_ && !inserting_) {
            update();
        }
    });
}

VariableCompleter::VariableCompleter(QPlainTextEdit* edit, VariableLister lister)
    : VariableCompleter(static_cast<QWidget*>(edit), std::move(lister), {}) {
    text_ = edit;
    // Mouse presses, context menus and drops go to the viewport.
    edit->viewport()->installEventFilter(this);
    connect(edit, &QPlainTextEdit::textChanged, this, &VariableCompleter::onTextChanged);
    // Scrolling moves the caret: the popup follows it, and closes when the caret leaves the view.
    const auto onScroll = [this] {
        if (popup_->isVisible() && !inserting_) {
            const QRect caret = text_->cursorRect();
            if (text_->viewport()->rect().intersects(caret)) {
                place(caret);
            } else {
                close();
            }
        }
    };
    connect(edit->verticalScrollBar(), &QScrollBar::valueChanged, this, onScroll);
    connect(edit->horizontalScrollBar(), &QScrollBar::valueChanged, this, onScroll);
    connect(edit, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (active_ && !inserting_) {
            update();
        }
    });
}

VariableCompleter::~VariableCompleter() {
    if (window_ != nullptr) {
        window_->removeEventFilter(this);
    }
    delete popup_;
}

bool VariableCompleter::isOpen() const { return popup_->isVisible(); }

void VariableCompleter::close() {
    active_ = false;
    popup_->hide();
    popup_->clear();
    all_.clear();
    if (window_ != nullptr) {
        window_->removeEventFilter(this);
        window_ = nullptr;
    }
}

QString VariableCompleter::textBeforeCursor() const {
    if (line_ != nullptr) {
        return line_->text().left(line_->cursorPosition());
    }
    // Only the tail that can matter: the name characters before the cursor and the two characters
    // before them (O(name length), however long the line is).
    const QTextCursor cursor = text_->textCursor();
    const QTextDocument* doc = text_->document();
    const int end = cursor.position();
    const int blockStart = cursor.block().position();
    int from = end;
    while (from > blockStart && isNameChar(doc->characterAt(from - 1))) {
        --from;
    }
    from = std::max(blockStart, from - 2);
    QString tail;
    tail.reserve(end - from);
    for (int i = from; i < end; ++i) {
        tail += doc->characterAt(i);
    }
    return tail;
}

QString VariableCompleter::textAfterCursor() const {
    if (line_ != nullptr) {
        return line_->text().mid(line_->cursorPosition(), 2);
    }
    const QTextCursor cursor = text_->textCursor();
    return cursor.block().text().mid(cursor.positionInBlock(), 2);
}

void VariableCompleter::onTextChanged() {
    const bool typed = std::exchange(typing_, false);
    if (inserting_) {
        return;
    }
    if (active_) {
        update();
        return;
    }
    if (typed && textBeforeCursor().endsWith(QStringLiteral("{{"))) {
        open();
    }
}

void VariableCompleter::open() {
    all_ = lister_ ? lister_() : std::vector<core::NamedVariable>{};
    active_ = true;
    if (window_ == nullptr) {
        window_ = field_->window();
        window_->installEventFilter(this);
    }
    update();
}

void VariableCompleter::update() {
    const QString before = textBeforeCursor();
    const std::optional<int> start = completionStart(before);
    if (!start) {
        close();
        return;
    }
    const QString typed = before.mid(*start);
    const bool functionTyped = !typed.isEmpty() && typed.at(0) >= u'A' && typed.at(0) <= u'Z';
    popup_->clear();
    // Variable names never start with an upper-case letter: then only functions match.
    if (!functionTyped && all_.empty()) {
        auto* row = new QTreeWidgetItem(popup_, {QString::fromUtf8(kNoVariablesText)});
        row->setFlags(Qt::NoItemFlags);
        row->setFirstColumnSpanned(true);
    } else if (!functionTyped) {
        const bool masked = masked_ && masked_();
        for (const core::NamedVariable& v : filterCompletions(all_, typed)) {
            auto* row = new QTreeWidgetItem(popup_, {QString::fromStdString(v.name),
                                                     QString::fromStdString(v.source.scope),
                                                     completionPreview(v.source, masked)});
            row->setData(kNameColumn, Qt::UserRole, QString::fromStdString(v.name));
            if (isMissingSecret(v.source)) {
                row->setFlags(Qt::NoItemFlags);
            }
        }
    }
    for (const core::FunctionInfo& f : filterFunctionCompletions(typed)) {
        auto* row = new QTreeWidgetItem(popup_, {QString::fromStdString(f.signature),
                                                 QString::fromUtf8(kFunctionScopeText),
                                                 QString::fromStdString(f.description)});
        row->setData(kNameColumn, Qt::UserRole, QString::fromStdString(f.name));
        row->setData(kNameColumn, kTakesArgumentsRole, f.takesArguments);
    }
    const int rows = popup_->topLevelItemCount();
    if (rows == 0) {
        popup_->hide();
        return;
    }
    popup_->setCurrentItem(nullptr);
    for (int i = 0; i < rows; ++i) {
        if (selectable(popup_->topLevelItem(i))) {
            popup_->setCurrentItem(popup_->topLevelItem(i));
            break;
        }
    }

    place(line_ != nullptr ? line_->inputMethodQuery(Qt::ImCursorRectangle).toRect()
                           : text_->cursorRect());
    if (!popup_->isVisible()) {
        popup_->show();
    }
}

void VariableCompleter::place(const QRect& caret) {
    // Size to the contents, at most kMaxVisibleRows rows, under the cursor (above it when there
    // is no room below).
    for (const int column : {kNameColumn, kScopeColumn, kValueColumn}) {
        popup_->resizeColumnToContents(column);
    }
    const int frame = 2 * popup_->frameWidth();
    const int width =
        std::min(kMaxPopupWidth, popup_->header()->length() + frame +
                                     popup_->style()->pixelMetric(QStyle::PM_ScrollBarExtent));
    const int rows = popup_->topLevelItemCount();
    const int rowHeight = std::max(1, popup_->sizeHintForRow(0));
    const int height = (std::min(rows, kMaxVisibleRows) * rowHeight) +
                       popup_->header()->sizeHint().height() + frame;
    // `caret` is in the coordinates of the widget the text is drawn in (the viewport of a text
    // editor, which sits right of the line numbers).
    const QWidget* drawnIn = text_ != nullptr ? text_->viewport() : field_;
    const QPoint below = drawnIn->mapToGlobal(caret.bottomLeft());
    const QPoint above = drawnIn->mapToGlobal(caret.topLeft());
    QPoint at = below;
    const QScreen* screen = QGuiApplication::screenAt(below);
    if (screen == nullptr) {
        screen = field_->screen();
    }
    if (screen != nullptr) {
        const QRect area = screen->availableGeometry();
        if (at.y() + height > area.bottom() && above.y() - height >= area.top()) {
            at.setY(above.y() - height);
        }
        at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() - width)));
    }
    popup_->setGeometry(QRect(at, QSize(width, height)));
}

void VariableCompleter::move(int step) {
    const int rows = popup_->topLevelItemCount();
    int index = popup_->indexOfTopLevelItem(popup_->currentItem());
    for (int i = 0; i < rows; ++i) {
        index = index < 0 ? (step > 0 ? 0 : rows - 1) : index + step;
        if (index < 0 || index >= rows) {
            return;
        }
        if (selectable(popup_->topLevelItem(index))) {
            popup_->setCurrentItem(popup_->topLevelItem(index));
            return;
        }
    }
}

void VariableCompleter::accept(const QTreeWidgetItem* item) {
    if (!selectable(item)) {
        return;
    }
    const QString name = item->data(kNameColumn, Qt::UserRole).toString();
    // A function that takes arguments gets `Name(`, the cursor after `(`.
    const bool takesArguments = item->data(kNameColumn, kTakesArgumentsRole).toBool();
    const QString before = textBeforeCursor();
    const std::optional<int> start = completionStart(before);
    close();
    if (!start || name.isEmpty()) {
        return;
    }
    const auto typedLength = static_cast<int>(before.size()) - *start;
    const QString insertion =
        takesArguments ? name + QLatin1Char('(') : completionInsertion(name, textAfterCursor());
    // Without its own `}}` the insertion steps over the `}}` already there.
    const bool closed = !takesArguments && insertion.size() == name.size();
    inserting_ = true;
    if (line_ != nullptr) {
        // One `insert` over the selected typed text: one undo step.
        const int cursor = line_->cursorPosition();
        line_->setSelection(cursor - typedLength, typedLength);
        line_->insert(insertion);
        if (closed) {
            line_->setCursorPosition(line_->cursorPosition() + 2);
        }
    } else {
        QTextCursor cursor = text_->textCursor();
        cursor.beginEditBlock();
        cursor.setPosition(cursor.position() - typedLength, QTextCursor::KeepAnchor);
        cursor.insertText(insertion);
        cursor.endEditBlock();
        if (closed) {
            cursor.movePosition(QTextCursor::Right, QTextCursor::MoveAnchor, 2);
        }
        text_->setTextCursor(cursor);
    }
    inserting_ = false;
}

bool VariableCompleter::handleKey(QKeyEvent* key) {
    if (isCtrlSpace(key)) {
        if (completionStart(textBeforeCursor())) {
            open();
            return true;
        }
        return false;
    }
    if (!active_ || !popup_->isVisible()) {
        if (active_ && key->key() == Qt::Key_Escape) {
            close();
        }
        return false;
    }
    if (!isPopupKey(key)) {
        if (stepsAside(key)) {
            close();
        }
        return false;
    }
    switch (key->key()) {
    case Qt::Key_Up:
        move(-1);
        return true;
    case Qt::Key_Down:
        move(1);
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Tab: {
        const QTreeWidgetItem* current = popup_->currentItem();
        if (selectable(current)) {
            accept(current);
            return true;
        }
        // Nothing to accept (no variables, only missing secrets): the key does its usual job.
        close();
        return false;
    }
    case Qt::Key_Escape:
        close();
        return true;
    default:
        return false;
    }
}

bool VariableCompleter::eventFilter(QObject* watched, QEvent* event) {
    if (watched == field_ || (text_ != nullptr && watched == text_->viewport())) {
        switch (event->type()) {
        case QEvent::ShortcutOverride: {
            // Keys the popup uses must reach the field, not a shortcut of the window.
            auto* key = static_cast<QKeyEvent*>(event);
            if ((isCtrlSpace(key) && completionStart(textBeforeCursor())) ||
                (popup_->isVisible() && isPopupKey(key))) {
                event->accept();
                return true;
            }
            if (popup_->isVisible() && stepsAside(key)) {
                close(); // a window shortcut (Send, next tab) may take the key
            }
            break;
        }
        case QEvent::KeyPress: {
            auto* key = static_cast<QKeyEvent*>(event);
            typing_ = false;
            if (handleKey(key)) {
                return true;
            }
            typing_ = isTyping(key);
            break;
        }
        case QEvent::KeyRelease:
        case QEvent::MouseButtonPress:
        case QEvent::ContextMenu:
        case QEvent::Drop:
            typing_ = false;
            break;
        case QEvent::FocusOut:
        case QEvent::Hide:
            typing_ = false;
            if (active_) {
                close();
            }
            break;
        default:
            break;
        }
    } else if (watched == window_ && active_) {
        if (event->type() == QEvent::Move || event->type() == QEvent::Resize ||
            event->type() == QEvent::WindowDeactivate || event->type() == QEvent::Hide) {
            close();
        }
    }
    return QObject::eventFilter(watched, event);
}

UrlVariableHighlighter* attachVariableSupport(QLineEdit* edit, VariableLookup lookup,
                                              VariableLister lister) {
    for (QObject* old : edit->findChildren<UrlVariableHighlighter*>(Qt::FindDirectChildrenOnly)) {
        delete old;
    }
    for (QObject* old : edit->findChildren<VariableCompleter*>(Qt::FindDirectChildrenOnly)) {
        delete old;
    }
    const std::function<bool()> masked = [edit] { return edit->echoMode() != QLineEdit::Normal; };
    auto* highlighter = new UrlVariableHighlighter(edit, std::move(lookup));
    highlighter->setMaskValues(masked);
    new VariableCompleter(edit, std::move(lister), masked);
    return highlighter;
}

} // namespace mr::ui
