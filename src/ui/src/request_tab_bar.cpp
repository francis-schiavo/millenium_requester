#include "request_tab_bar.h"

#include "method_colors.h"
#include "method_delegate.h"

#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QFont>
#include <QFontMetricsF>
#include <QLatin1Char>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QRect>
#include <QRegion>
#include <QSize>
#include <QString>
#include <QStyleFactory>
#include <QStyleOptionTab>
#include <QTabBar>
#include <QWidget>
#include <cmath>
#include <utility>

namespace mr::ui::detail {

namespace {

/// The span of the method word in a tab title: the first word after an optional `kUnsavedMark`.
std::pair<qsizetype, qsizetype> titleMethodSpan(const QString& title) {
    const qsizetype start = title.startsWith(kUnsavedMark) ? 1 : 0;
    const qsizetype space = title.indexOf(QLatin1Char(' '), start);
    const qsizetype end = space < 0 ? title.size() : space;
    return {start, end - start};
}

/// Draws the tab text as the wrapped style does, except for the method word. Every tab label goes
/// through `drawItemText`, also when a style sheet rule with a box (padding, border) makes the
/// style sheet style draw the label itself and skip `drawControl`.
class TitleStyle : public QProxyStyle {
  public:
    /// Wraps `base` (owned by the proxy).
    explicit TitleStyle(QStyle* base) : QProxyStyle(base) {}

    /// Draws `text` whole with the method word's box left out, then the word in its colour; in
    /// italic when it starts with `kUnsavedMark`.
    void drawItemText(QPainter* painter, const QRect& rect, int flags, const QPalette& palette,
                      bool enabled, const QString& text,
                      QPalette::ColorRole textRole) const override {
        if (!text.startsWith(kUnsavedMark)) {
            drawTitle(painter, rect, flags, palette, enabled, text, textRole);
            return;
        }
        painter->save();
        QFont font = painter->font();
        font.setItalic(true);
        painter->setFont(font);
        drawTitle(painter, rect, flags, palette, enabled, text, textRole);
        painter->restore();
    }

  private:
    /// `drawItemText` in the painter's current font.
    void drawTitle(QPainter* painter, const QRect& rect, int flags, const QPalette& palette,
                   bool enabled, const QString& text, QPalette::ColorRole textRole) const {
        // `QTabBar` hands over its text already elided, with `&&` for a literal `&`.
        QString plain = text;
        plain.replace(QStringLiteral("&&"), QStringLiteral("&"));
        const auto span = titleMethodSpan(plain);
        const QColor colour =
            span.second > 0 ? methodColor(plain.mid(span.first, span.second)) : QColor();
        if (!enabled || !colour.isValid() || painter->layoutDirection() == Qt::RightToLeft ||
            painter->transform().isRotating() || (flags & Qt::TextWordWrap) != 0) {
            QProxyStyle::drawItemText(painter, rect, flags, palette, enabled, text, textRole);
            return;
        }
        const MethodWordPlace place =
            placeMethodWord(QFontMetricsF(painter->font()), rect, flags, plain, span);
        painter->save();
        painter->setClipRegion(QRegion(rect.adjusted(-4, -4, 4, 4)) - QRegion(place.box),
                               Qt::IntersectClip);
        QProxyStyle::drawItemText(painter, rect, flags, palette, enabled, text, textRole);
        painter->restore();
        drawMethodWord(painter, place, colour);
    }
};

} // namespace

RequestTabBar::RequestTabBar(QWidget* parent) : QTabBar(parent) { syncStyle(); }

QSize RequestTabBar::tabSizeHint(int index) const {
    QSize size = QTabBar::tabSizeHint(index);
    const QString title = tabText(index);
    if (!title.startsWith(kUnsavedMark)) {
        return size;
    }
    QFont italicFont = font();
    italicFont.setItalic(true);
    const qreal extra = QFontMetricsF(italicFont).horizontalAdvance(title) -
                        QFontMetricsF(font()).horizontalAdvance(title);
    if (extra > 0) {
        size.rwidth() += static_cast<int>(std::ceil(extra));
    }
    return size;
}

void RequestTabBar::syncStyle() {
    if (syncing_) {
        return; // `setStyle` below sends a StyleChange
    }
    // Under a style sheet the application's style is the style sheet style, which has no name:
    // the skin's style comes from the property `applySkin` sets.
    QString wanted = qApp->property("mr.baseStyleName").toString();
    if (wanted.isEmpty()) {
        wanted = QApplication::style()->name();
    }
    // A bar with a style of its own is wrapped in the style sheet style only when the style is
    // set, so a style sheet that came or went since needs a new wrap.
    const bool sheetWanted = !qApp->styleSheet().isEmpty();
    const bool sheetWrapped = style()->inherits("QStyleSheetStyle");
    if (proxy_ != nullptr && proxy_->baseStyle()->name() == wanted && sheetWanted == sheetWrapped) {
        return;
    }
    QStyle* base = QStyleFactory::create(wanted);
    if (base == nullptr) {
        base = QStyleFactory::create(QStringLiteral("Fusion"));
    }
    auto* fresh = new TitleStyle(base);
    fresh->setParent(this);
    QProxyStyle* old = proxy_;
    proxy_ = fresh;
    syncing_ = true;
    setStyle(fresh);
    syncing_ = false;
    if (old != nullptr) {
        old->deleteLater();
    }
}

void RequestTabBar::changeEvent(QEvent* event) {
    QTabBar::changeEvent(event);
    // A new skin arrives as a style, palette and font change; a style sheet change follows them
    // as a palette and font change on the widgets that have a style of their own.
    if (event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange ||
        event->type() == QEvent::FontChange) {
        syncStyle();
    }
}

} // namespace mr::ui::detail
