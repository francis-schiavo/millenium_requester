#include "method_delegate.h"

#include "method_colors.h"

#include <QApplication>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QPainter>
#include <QStyle>

namespace mr::ui::detail {

namespace {

bool isWordChar(QChar c) {
    return c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_');
}

std::pair<qsizetype, qsizetype> wordSpan(const QString& text, const QString& word) {
    if (word.isEmpty()) {
        return {-1, 0};
    }
    for (qsizetype at = text.indexOf(word, 0, Qt::CaseInsensitive); at >= 0;
         at = text.indexOf(word, at + 1, Qt::CaseInsensitive)) {
        const qsizetype end = at + word.size();
        const bool startsWord = at == 0 || !isWordChar(text.at(at - 1));
        const bool endsWord = end == text.size() || !isWordChar(text.at(end));
        if (startsWord && endsWord) {
            return {at, word.size()};
        }
    }
    return {-1, 0};
}

} // namespace

std::pair<qsizetype, qsizetype> methodSpan(const QString& text, const QString& method) {
    const auto full = wordSpan(text, method);
    const QString upper = method.toUpper();
    QString shortWord;
    if (upper == QLatin1String("DELETE")) {
        shortWord = QStringLiteral("DEL");
    } else if (upper == QLatin1String("OPTIONS")) {
        shortWord = QStringLiteral("OPT");
    }
    const auto abbreviated = wordSpan(text, shortWord);
    if (full.first < 0) {
        return abbreviated;
    }
    return abbreviated.first >= 0 && abbreviated.first < full.first ? abbreviated : full;
}

void drawMethodText(QPainter* painter, const QRect& rect, int flags, const QString& text,
                    std::pair<qsizetype, qsizetype> span, const QColor& normal,
                    const QColor& method) {
    const QFontMetricsF fm(painter->font());
    const QString before = text.left(span.first);
    const QString word = text.mid(span.first, span.second);
    const QString after = text.mid(span.first + span.second);
    const qreal beforeWidth = fm.horizontalAdvance(before);
    const qreal wordEnd = fm.horizontalAdvance(before + word);
    const qreal total = fm.horizontalAdvance(text);

    qreal x = rect.left();
    if ((flags & Qt::AlignRight) != 0) {
        x = rect.left() + rect.width() - total;
    } else if ((flags & Qt::AlignHCenter) != 0) {
        x = rect.left() + ((rect.width() - total) / 2);
    }
    qreal y = rect.top();
    if ((flags & Qt::AlignBottom) != 0) {
        y = rect.top() + rect.height() - fm.height();
    } else if ((flags & Qt::AlignVCenter) != 0) {
        y = rect.top() + ((rect.height() - fm.height()) / 2);
    }
    const qreal baseline = y + fm.ascent();

    const QPen saved = painter->pen();
    painter->setPen(normal);
    painter->drawText(QPointF(x, baseline), before);
    painter->drawText(QPointF(x + wordEnd, baseline), after);
    painter->setPen(method);
    painter->drawText(QPointF(x + beforeWidth, baseline), word);
    painter->setPen(saved);
}

MethodDelegate::MethodDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

void MethodDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                           const QModelIndex& index) const {
    const QVariant methodData = index.data(kMethodRole);
    const bool plain = !methodData.isValid() || (option.state & QStyle::State_Selected) != 0 ||
                       option.direction == Qt::RightToLeft;
    const QColor colour = plain ? QColor() : methodColor(methodData.toString());
    if (!colour.isValid()) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QWidget* widget = opt.widget;
    const QStyle* style = widget != nullptr ? widget->style() : QApplication::style();

    // The style draws everything (background, icon, focus) without the text (so a style sheet
    // colour cannot draw it a second time); the text is drawn over it in pieces.
    const QString text = opt.text;
    QStyleOptionViewItem hidden = opt;
    hidden.text.clear();
    style->drawControl(QStyle::CE_ItemViewItem, &hidden, painter, widget);

    const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, widget) + 1;
    const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget)
                               .adjusted(margin, 0, -margin, 0);
    const QString shown =
        QFontMetrics(opt.font).elidedText(text, opt.textElideMode, textRect.width());
    const QPalette::ColorGroup group =
        (opt.state & QStyle::State_Enabled) == 0
            ? QPalette::Disabled
            : ((opt.state & QStyle::State_Active) != 0 ? QPalette::Normal : QPalette::Inactive);
    const QColor normal = opt.palette.color(group, QPalette::Text);

    painter->save();
    painter->setFont(opt.font);
    painter->setClipRect(textRect);
    const auto span = methodSpan(shown, methodData.toString());
    if (span.first < 0) {
        painter->setPen(normal);
        painter->drawText(textRect, static_cast<int>(opt.displayAlignment), shown);
    } else {
        drawMethodText(painter, textRect, static_cast<int>(opt.displayAlignment), shown, span,
                       normal, colour);
    }
    painter->restore();
}

} // namespace mr::ui::detail
