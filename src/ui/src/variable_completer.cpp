#include "variable_completer.h"

#include <QAbstractItemView>
#include <QEvent>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScreen>
#include <QStyle>
#include <QTextBlock>
#include <QTextCursor>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <algorithm>
#include <utility>

namespace mr::ui {

namespace {

constexpr int kNameColumn = 0;
constexpr int kScopeColumn = 1;
constexpr int kValueColumn = 2;
/// The popup shows at most this many rows before it scrolls.
constexpr int kMaxVisibleRows = 10;
/// The popup is never wider than this many pixels.
constexpr int kMaxPopupWidth = 640;

bool isNameChar(QChar c) {
    const char16_t u = c.unicode();
    return (u >= u'a' && u <= u'z') || (u >= u'0' && u <= u'9') || u == u'_';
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

bool isPopupKey(int key) {
    return key == Qt::Key_Up || key == Qt::Key_Down || key == Qt::Key_Return ||
           key == Qt::Key_Enter || key == Qt::Key_Tab || key == Qt::Key_Escape;
}

bool isCtrlSpace(const QKeyEvent* key) {
    return key->key() == Qt::Key_Space && key->modifiers() == Qt::ControlModifier;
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
    connect(edit, &QPlainTextEdit::textChanged, this, &VariableCompleter::onTextChanged);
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
    const QTextCursor cursor = text_->textCursor();
    return cursor.block().text().left(cursor.positionInBlock());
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
    popup_->clear();
    if (all_.empty()) {
        auto* row = new QTreeWidgetItem(popup_, {QString::fromUtf8(kNoVariablesText)});
        row->setFlags(Qt::NoItemFlags);
        row->setFirstColumnSpanned(true);
    } else {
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

    // Size to the contents, at most kMaxVisibleRows rows, under the cursor (above it when there
    // is no room below).
    for (const int column : {kNameColumn, kScopeColumn, kValueColumn}) {
        popup_->resizeColumnToContents(column);
    }
    const int frame = 2 * popup_->frameWidth();
    const int width =
        std::min(kMaxPopupWidth, popup_->header()->length() + frame +
                                     popup_->style()->pixelMetric(QStyle::PM_ScrollBarExtent));
    const int rowHeight = std::max(1, popup_->sizeHintForRow(0));
    const int height = (std::min(rows, kMaxVisibleRows) * rowHeight) +
                       popup_->header()->sizeHint().height() + frame;
    const QRect cursorRect = line_ != nullptr
                                 ? line_->inputMethodQuery(Qt::ImCursorRectangle).toRect()
                                 : text_->cursorRect();
    QPoint at = field_->mapToGlobal(cursorRect.bottomLeft());
    if (const QScreen* screen = field_->screen(); screen != nullptr) {
        const QRect area = screen->availableGeometry();
        if (at.y() + height > area.bottom()) {
            at.setY(field_->mapToGlobal(cursorRect.topLeft()).y() - height);
        }
        at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() - width)));
    }
    popup_->setGeometry(QRect(at, QSize(width, height)));
    if (!popup_->isVisible()) {
        popup_->show();
    }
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
    const QString before = textBeforeCursor();
    const std::optional<int> start = completionStart(before);
    close();
    if (!start || name.isEmpty()) {
        return;
    }
    const auto typedLength = static_cast<int>(before.size()) - *start;
    const QString insertion = completionInsertion(name, textAfterCursor());
    const bool closed = insertion.size() == name.size();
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
        } else {
            close();
        }
        return true;
    }
    case Qt::Key_Escape:
        close();
        return true;
    default:
        return false;
    }
}

bool VariableCompleter::eventFilter(QObject* watched, QEvent* event) {
    if (watched == field_) {
        switch (event->type()) {
        case QEvent::ShortcutOverride: {
            // Keys the popup uses must reach the field, not a shortcut of the window.
            auto* key = static_cast<QKeyEvent*>(event);
            if ((isCtrlSpace(key) && completionStart(textBeforeCursor())) ||
                (popup_->isVisible() && isPopupKey(key->key()))) {
                event->accept();
                return true;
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

} // namespace mr::ui
