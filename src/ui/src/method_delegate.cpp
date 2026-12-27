#include "method_delegate.h"

#include "method_colors.h"

#include <QApplication>
#include <QChar>
#include <QColor>
#include <QFontMetrics>
#include <QFontMetricsF>
#include <QLatin1Char>
#include <QLatin1String>
#include <QModelIndex>
#include <QObject>
#include <QPainter>
#include <QRegion>
#include <QString>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QWidget>
#include <cmath>
#include <utility>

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

MethodWordPlace placeMethodWord(const QFontMetricsF& fm, const QRect& rect, int flags,
                                const QString& text, std::pair<qsizetype, qsizetype> span) {
    const QString before = text.left(span.first);
    const QString word = text.mid(span.first, span.second);
    const qreal beforeWidth = fm.horizontalAdvance(before);
    const qreal wordWidth = fm.horizontalAdvance(before + word) - beforeWidth;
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
    MethodWordPlace place;
    place.word = word;
    place.baseline = QPointF(x + beforeWidth, y + fm.ascent());
    place.box = QRect(
        QPoint(static_cast<int>(std::floor(x + beforeWidth)), static_cast<int>(std::floor(y))),
        QPoint(static_cast<int>(std::ceil(x + beforeWidth + wordWidth)),
               static_cast<int>(std::ceil(y + fm.height()))));
    return place;
}

void drawMethodWord(QPainter* painter, const MethodWordPlace& place, const QColor& method) {
    painter->save();
    painter->setClipRect(place.box, Qt::IntersectClip);
    painter->setPen(method);
    painter->drawText(place.baseline, place.word);
    painter->restore();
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

    const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, widget) + 1;
    const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, widget)
                               .adjusted(margin, 0, -margin, 0);
    const QString shown =
        QFontMetrics(opt.font).elidedText(opt.text, opt.textElideMode, textRect.width());
    const auto span = methodSpan(shown, methodData.toString());
    if (span.first < 0) {
        QStyledItemDelegate::paint(painter, option, index);
        return;
    }
    const MethodWordPlace place = placeMethodWord(
        QFontMetricsF(opt.font), textRect, static_cast<int>(opt.displayAlignment), shown, span);

    // The style draws the whole row, its text in the style's own colour (a style sheet `color`
    // rule included), everywhere but in the method word's box; then it draws the box without text
    // (the two clips do not overlap, so nothing is drawn twice) and the word goes on top.
    painter->save();
    painter->setClipRegion(QRegion(opt.rect) - QRegion(place.box), Qt::IntersectClip);
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, widget);
    painter->restore();
    QStyleOptionViewItem hidden = opt;
    hidden.text.clear();
    painter->save();
    painter->setClipRect(place.box, Qt::IntersectClip);
    style->drawControl(QStyle::CE_ItemViewItem, &hidden, painter, widget);
    painter->restore();
    painter->save();
    painter->setFont(opt.font);
    drawMethodWord(painter, place, colour);
    painter->restore();
}

} // namespace mr::ui::detail
