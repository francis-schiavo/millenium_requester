/// @file
/// Internal: a one-line label that elides a long text instead of growing.
#pragma once

#include <QLabel>

namespace mr::ui {

/// A plain-text label that never asks its layout for the width of its whole text: a text wider
/// than the label is drawn elided at the right, and its tooltip shows the full text. `text()`
/// keeps the full text. Used for the status bar message, which can be long (for example a
/// refusal naming many variables).
class ElidedLabel : public QLabel {
    Q_OBJECT

  public:
    /// Creates the label showing `initial`.
    explicit ElidedLabel(const QString& initial = {}, QWidget* parent = nullptr);

    /// The height of one line and the width of a few characters, whatever the text.
    [[nodiscard]] QSize minimumSizeHint() const override;

    /// True if the text does not fit the label's width and is drawn elided.
    [[nodiscard]] bool isElided() const;

  protected:
    /// Draws the text, elided when it does not fit.
    void paintEvent(QPaintEvent* event) override;
    /// Shows the full text as the tooltip while it is elided (unless a tooltip is set).
    bool event(QEvent* event) override;
};

} // namespace mr::ui
