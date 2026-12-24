/// @file
/// Internal: the request tab bar, which paints the method word of each title in colour.
#pragma once

#include <QElapsedTimer>
#include <QPoint>
#include <QTabBar>

namespace mr::ui::detail {

/// The tab bar of `RequestTabs`. Each title (`• GET name` or `GET name`) is painted with the
/// method word, the first word after an optional `• `, in the active skin's colour for that
/// method; the `• ` and the name keep the normal colour. The bar has no style of its own: `QTabBar`
/// draws every tab with the application's style and style sheet, leaving out the text of titles
/// with a coloured method, which the bar then draws itself. While a tab is dragged (and while the
/// tabs settle afterwards) `QTabBar` draws all titles, uncoloured. Tab texts, sizes, elision, close
/// buttons and drag-to-move are those of `QTabBar`.
class RequestTabBar : public QTabBar {
    Q_OBJECT

  public:
    /// Creates the tab bar.
    explicit RequestTabBar(QWidget* parent = nullptr);

  protected:
    /// Lets `QTabBar` paint, then draws the coloured titles.
    void paintEvent(QPaintEvent* event) override;
    /// Leaves out the text of a coloured title while `QTabBar` paints.
    void initStyleOption(QStyleOptionTab* option, int tabIndex) const override;
    /// Remembers where a possible drag starts.
    void mousePressEvent(QMouseEvent* event) override;
    /// Notices a drag.
    void mouseMoveEvent(QMouseEvent* event) override;
    /// Ends a drag; titles are coloured again once the tabs have settled.
    void mouseReleaseEvent(QMouseEvent* event) override;

  private:
    /// True unless a tab is being dragged or the tabs are still settling after a drag.
    [[nodiscard]] bool colouring() const;

    bool painting_ = false;
    bool pressed_ = false;
    bool dragging_ = false;
    QPoint pressPos_;
    QElapsedTimer settling_;
    int settleMs_ = 0;
};

} // namespace mr::ui::detail
