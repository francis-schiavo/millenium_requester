/// @file
/// Internal: painting the HTTP method word of a row in its skin colour (private to mr_ui).
#pragma once

#include <QColor>
#include <QFontMetricsF>
#include <QPointF>
#include <QRect>
#include <QString>
#include <QStyledItemDelegate>
#include <utility>

class QPainter;

namespace mr::ui::detail {

/// Start and length of the first whole-word, case-insensitive occurrence of `method` in `text`;
/// for DELETE/OPTIONS, of whichever of the full word and `DEL`/`OPT` comes first. `{-1, 0}` if
/// none. A word is bounded by the text's ends or by characters that are not letters, digits, `-`
/// or `_`.
std::pair<qsizetype, qsizetype> methodSpan(const QString& text, const QString& method);

/// Where the method word sits when `text` is drawn on one line in `rect`, placed by the alignment
/// bits of `flags`.
struct MethodWordPlace {
    /// The word itself.
    QString word;
    /// Where its baseline starts.
    QPointF baseline;
    /// The pixels it covers: its advance wide, one line high.
    QRect box;
};

/// The place of the characters of `span` in `text`, drawn with the font of `fm`.
MethodWordPlace placeMethodWord(const QFontMetricsF& fm, const QRect& rect, int flags,
                                const QString& text, std::pair<qsizetype, qsizetype> span);

/// Draws the word of `place` in `method`, clipped to its box. Uses the painter's font.
void drawMethodWord(QPainter* painter, const MethodWordPlace& place, const QColor& method);

/// An item delegate that paints the method word of a row (the item's `kMethodRole` data) in the
/// active skin's colour for that method and the rest of the text normally. Selected rows, rows
/// without `kMethodRole` and methods without a colour are painted as `QStyledItemDelegate` does.
class MethodDelegate : public QStyledItemDelegate {
    Q_OBJECT

  public:
    /// Creates the delegate.
    explicit MethodDelegate(QObject* parent = nullptr);

    /// Paints the row, the method word in its colour.
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
};

} // namespace mr::ui::detail
