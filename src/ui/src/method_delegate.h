/// @file
/// Internal: painting the HTTP method word of a row in its skin colour (private to mr_ui).
#pragma once

#include <QColor>
#include <QString>
#include <QStyledItemDelegate>
#include <utility>

class QPainter;
class QRect;

namespace mr::ui::detail {

/// Start and length of the first whole-word, case-insensitive occurrence of `method` in `text`
/// (or of `DEL`/`OPT` when `method` is DELETE/OPTIONS and the full word is absent); `{-1, 0}` if
/// none. A word is bounded by the text's ends or by characters that are not letters, digits, `-`
/// or `_`.
std::pair<qsizetype, qsizetype> methodSpan(const QString& text, const QString& method);

/// Draws `text` on one line in `rect`, placed by the alignment bits of `flags`, in `normal` with
/// the characters of `span` in `method`. Uses the painter's font; restores the pen.
void drawMethodText(QPainter* painter, const QRect& rect, int flags, const QString& text,
                    std::pair<qsizetype, qsizetype> span, const QColor& normal,
                    const QColor& method);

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
