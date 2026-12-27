/// @file
/// Internal: the request tab bar, which paints the method word of each title in colour.
#pragma once

#include <QTabBar>

class QProxyStyle;

namespace mr::ui::detail {

/// The tab bar of `RequestTabs`. Each title (`• GET name` or `GET name`) is painted with the
/// method word, the first word after an optional `• `, in the active skin's colour for that
/// method; the `• ` and the name are drawn by the style as for any tab, so a style sheet `color`
/// rule on `QTabBar::tab` reaches them. The bar wraps the application's style in a proxy that
/// draws the title label: the whole title with the method word's box clipped out, then the word
/// in its colour. The proxy follows a change of the application's style. Tab texts, sizes,
/// elision, close buttons and drag-to-move (the moving tab's image included) are those of
/// `QTabBar`. A `&` in a title must be written `&&`, as in any `QTabBar` text.
class RequestTabBar : public QTabBar {
    Q_OBJECT

  public:
    /// Creates the tab bar.
    explicit RequestTabBar(QWidget* parent = nullptr);

  protected:
    /// Follows a change of the application's style.
    void changeEvent(QEvent* event) override;

  private:
    /// Wraps the application's current style when the proxy wraps another one.
    void syncStyle();

    QProxyStyle* proxy_ = nullptr;
    bool syncing_ = false;
};

} // namespace mr::ui::detail
