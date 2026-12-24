/// @file
/// Internal: the request tab bar, which paints the method word of each title in colour.
#pragma once

#include <QString>
#include <QTabBar>

class QProxyStyle;

namespace mr::ui::detail {

/// The tab bar of `RequestTabs`. Each title (`• GET name` or `GET name`) is painted with the
/// method word, the first word after an optional `• `, in the active skin's colour for that
/// method; the `• ` and the name keep the normal colour. Tab texts, sizes, elision, close buttons
/// and drag-to-move are those of `QTabBar`: only the drawing of the title text changes, through a
/// private proxy of the application's style that follows a skin switch.
class RequestTabBar : public QTabBar {
    Q_OBJECT

  public:
    /// Creates the tab bar.
    explicit RequestTabBar(QWidget* parent = nullptr);

  protected:
    /// Re-creates the drawing style when the application's style changes.
    void changeEvent(QEvent* event) override;

  private:
    /// Uses a proxy of the application's current style, unless it already does.
    void followAppStyle();

    QProxyStyle* style_ = nullptr;
    QString baseName_;
};

} // namespace mr::ui::detail
