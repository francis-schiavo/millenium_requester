#include "request_tab_bar.h"

#include "method_colors.h"
#include "method_delegate.h"

#include <QApplication>
#include <QEvent>
#include <QPainter>
#include <QProxyStyle>
#include <QStyleFactory>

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

/// The application's style with tab titles drawn by `drawMethodText`.
class TabTitleStyle : public QProxyStyle {
  public:
    explicit TabTitleStyle(QStyle* base) : QProxyStyle(base) {}

    void drawItemText(QPainter* painter, const QRect& rect, int flags, const QPalette& pal,
                      bool enabled, const QString& text,
                      QPalette::ColorRole textRole) const override {
        const auto span = titleMethodSpan(text);
        const QColor colour =
            span.second > 0 ? methodColor(text.mid(span.first, span.second)) : QColor();
        // Mnemonics (`&`), disabled and right-to-left text keep the style's drawing.
        if (!colour.isValid() || !enabled || textRole == QPalette::NoRole ||
            text.contains(QLatin1Char('&')) || painter->layoutDirection() == Qt::RightToLeft) {
            QProxyStyle::drawItemText(painter, rect, flags, pal, enabled, text, textRole);
            return;
        }
        drawMethodText(painter, rect, flags, text, span, pal.color(textRole), colour);
    }
};

/// The name of the application's style; a style sheet hides it, so the skin's name comes first.
QString appStyleName() {
    QString name = qApp->property("mr.styleName").toString();
    if (name.isEmpty()) {
        name = QApplication::style()->name();
    }
    return name.isEmpty() ? QStringLiteral("Fusion") : name;
}

} // namespace

RequestTabBar::RequestTabBar(QWidget* parent) : QTabBar(parent) { followAppStyle(); }

void RequestTabBar::changeEvent(QEvent* event) {
    QTabBar::changeEvent(event);
    if (event->type() == QEvent::StyleChange) {
        followAppStyle();
    }
}

void RequestTabBar::followAppStyle() {
    const QString name = appStyleName();
    if (style_ != nullptr && name.compare(baseName_, Qt::CaseInsensitive) == 0) {
        return;
    }
    QStyle* base = QStyleFactory::create(name);
    if (base == nullptr) {
        return;
    }
    QProxyStyle* old = style_;
    baseName_ = name;
    style_ = new TabTitleStyle(base);
    style_->setParent(this);
    setStyle(style_);
    if (old != nullptr) {
        old->deleteLater();
    }
}

} // namespace mr::ui::detail
