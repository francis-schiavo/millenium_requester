#include "request_tab_bar.h"

#include "method_colors.h"
#include "method_delegate.h"

#include <QApplication>
#include <QPainter>
#include <QProxyStyle>
#include <QRegion>
#include <QStyleFactory>
#include <QStyleOptionTab>

namespace mr::ui::detail {

namespace {

const QString kModifiedMarker = QStringLiteral("\u2022 ");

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

/// Draws the tab label as the wrapped style does, except for the method word.
class TitleStyle : public QProxyStyle {
  public:
    /// Wraps `base` (owned by the proxy).
    explicit TitleStyle(QStyle* base) : QProxyStyle(base) {}

    /// Draws the whole label with the method word's box left out, then the word in its colour.
    void drawControl(ControlElement element, const QStyleOption* option, QPainter* painter,
                     const QWidget* widget) const override {
        const auto* tab = qstyleoption_cast<const QStyleOptionTab*>(option);
        if (element != CE_TabBarTabLabel || tab == nullptr || !horizontal(tab->shape) ||
            (tab->state & State_Enabled) == 0 || tab->direction == Qt::RightToLeft) {
            QProxyStyle::drawControl(element, option, painter, widget);
            return;
        }
        // `QTabBar` hands over its text already elided, with `&&` for a literal `&`.
        QString text = tab->text;
        text.replace(QStringLiteral("&&"), QStringLiteral("&"));
        const auto span = titleMethodSpan(text);
        const QColor colour =
            span.second > 0 ? methodColor(text.mid(span.first, span.second)) : QColor();
        if (!colour.isValid()) {
            QProxyStyle::drawControl(element, option, painter, widget);
            return;
        }
        const QRect textRect = subElementRect(SE_TabBarTabText, tab, widget);
        const MethodWordPlace place =
            placeMethodWord(QFontMetricsF(painter->font()), textRect, Qt::AlignCenter, text, span);
        painter->save();
        painter->setClipRegion(QRegion(tab->rect) - QRegion(place.box), Qt::IntersectClip);
        QProxyStyle::drawControl(element, option, painter, widget);
        painter->restore();
        drawMethodWord(painter, place, colour);
    }
};

} // namespace

RequestTabBar::RequestTabBar(QWidget* parent) : QTabBar(parent) { syncStyle(); }

void RequestTabBar::syncStyle() {
    if (syncing_) {
        return; // `setStyle` below sends a StyleChange
    }
    const QString wanted = QApplication::style()->name();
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
    delete old;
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
