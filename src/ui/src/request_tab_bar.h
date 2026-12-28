/// @file
/// Internal: the request tab bar, which paints the method word of each title in colour.
#pragma once

#include <QChar>
#include <QTabBar>

class QProxyStyle;
class QSize;

namespace mr::ui::detail {

/// Put first in a tab title, this invisible mark (U+200B) has the title drawn in italic: the
/// request in the tab is not saved.
inline constexpr QChar kUnsavedMark{0x200B};

/// The tab bar of `RequestTabs`. Each title (`GET name`, optionally after `kUnsavedMark`) is
/// painted with the method word, the first word after the optional mark, in the active skin's
/// colour for that method; the name is drawn by the style as for any tab, so a style sheet `color`
/// rule on `QTabBar::tab` reaches it. A title that starts with `kUnsavedMark` is drawn in italic,
/// and its tab is widened by what the italic font needs more. The bar wraps the application's
/// style in a proxy that draws the title label: the whole title with the method word's box clipped
/// out, then the word in its colour. The proxy follows a change of the application's style. Tab
/// texts, elision, close buttons and drag-to-move (the moving tab's image included) are those of
/// `QTabBar`. A `&` in a title must be written `&&`, as in any `QTabBar` text.
class RequestTabBar : public QTabBar {
    Q_OBJECT

  public:
    /// Creates the tab bar.
    explicit RequestTabBar(QWidget* parent = nullptr);

  protected:
    /// `QTabBar`'s size, widened for an italic (unsaved) title.
    [[nodiscard]] QSize tabSizeHint(int index) const override;
    /// Follows a change of the application's style.
    void changeEvent(QEvent* event) override;

  private:
    /// Wraps the application's current style when the proxy wraps another one.
    void syncStyle();

    QProxyStyle* proxy_ = nullptr;
    bool syncing_ = false;
};

} // namespace mr::ui::detail
