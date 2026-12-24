#include "request_tab_bar.h"

#include "method_colors.h"
#include "method_delegate.h"

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QRegion>
#include <QStyle>
#include <QStyleOptionTab>
#include <QTimer>
#include <QToolButton>

namespace mr::ui::detail {

namespace {

const QString kModifiedMarker = QStringLiteral("\u2022 ");
constexpr int kSettleMarginMs = 50;

/// The span of the method word in a tab title: the first word after an optional `• `.
std::pair<qsizetype, qsizetype> titleMethodSpan(const QString& title) {
    const qsizetype start = title.startsWith(kModifiedMarker) ? kModifiedMarker.size() : 0;
    const qsizetype space = title.indexOf(QLatin1Char(' '), start);
    const qsizetype end = space < 0 ? title.size() : space;
    return {start, end - start};
}

bool horizontal(QTabBar::Shape shape) {
    return shape == QTabBar::RoundedNorth || shape == QTabBar::RoundedSouth ||
           shape == QTabBar::TriangularNorth || shape == QTabBar::TriangularSouth;
}

/// The colour of the method in a tab drawn with `option`; invalid when the title is not coloured
/// (no colour, disabled tab, right-to-left).
QColor titleColour(const QStyleOptionTab& option) {
    if ((option.state & QStyle::State_Enabled) == 0 || option.direction == Qt::RightToLeft) {
        return {};
    }
    const auto span = titleMethodSpan(option.text);
    return span.second > 0 ? methodColor(option.text.mid(span.first, span.second)) : QColor();
}

} // namespace

RequestTabBar::RequestTabBar(QWidget* parent) : QTabBar(parent) {}

bool RequestTabBar::colouring() const {
    return !dragging_ && horizontal(shape()) &&
           (!settling_.isValid() || settling_.elapsed() >= settleMs_);
}

void RequestTabBar::initStyleOption(QStyleOptionTab* option, int tabIndex) const {
    QTabBar::initStyleOption(option, tabIndex);
    if (painting_ && titleColour(*option).isValid()) {
        option->text.clear();
    }
}

void RequestTabBar::paintEvent(QPaintEvent* event) {
    const bool colour = colouring();
    painting_ = colour;
    QTabBar::paintEvent(event);
    painting_ = false;
    if (!colour) {
        return;
    }
    QPainter painter(this);
    painter.setFont(font());
    // Titles never run under the scroll buttons, as with `QTabBar`.
    QRegion clip(rect());
    for (const QToolButton* button : findChildren<QToolButton*>(Qt::FindDirectChildrenOnly)) {
        if (button->isVisible()) {
            clip -= button->geometry();
        }
    }
    painter.setClipRegion(clip);
    for (int i = 0; i < count(); ++i) {
        if (!isTabVisible(i)) {
            continue;
        }
        QStyleOptionTab option;
        initStyleOption(&option, i);
        const QColor method = titleColour(option);
        if (!method.isValid()) {
            continue;
        }
        const QRect textRect = style()->subElementRect(QStyle::SE_TabBarTabText, &option, this);
        // `option.text` is already elided by `QTabBar` (when an elide mode is set);
        // `drawMethodText` does not elide again.
        drawMethodText(&painter, textRect, Qt::AlignCenter, option.text,
                       titleMethodSpan(option.text), option.palette.color(QPalette::WindowText),
                       method);
    }
}

void RequestTabBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        pressed_ = true;
        dragging_ = false; // a release that never arrived must not keep the titles uncoloured
        pressPos_ = event->position().toPoint();
    }
    QTabBar::mousePressEvent(event);
}

void RequestTabBar::mouseMoveEvent(QMouseEvent* event) {
    if ((event->buttons() & Qt::LeftButton) == 0 && (pressed_ || dragging_)) {
        pressed_ = false; // the release was lost (for example to a popup)
        if (dragging_) {
            dragging_ = false;
            update();
        }
    }
    if (pressed_ && !dragging_ && isMovable() &&
        (event->position().toPoint() - pressPos_).manhattanLength() >=
            QApplication::startDragDistance()) {
        dragging_ = true;
        update();
    }
    QTabBar::mouseMoveEvent(event);
}

void RequestTabBar::mouseReleaseEvent(QMouseEvent* event) {
    QTabBar::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton) {
        return;
    }
    pressed_ = false;
    if (dragging_) {
        dragging_ = false;
        settleMs_ = style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, this) +
                    kSettleMarginMs;
        settling_.start();
        QTimer::singleShot(settleMs_, this, qOverload<>(&QWidget::update));
    }
}

} // namespace mr::ui::detail
