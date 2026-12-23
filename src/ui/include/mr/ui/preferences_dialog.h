/// @file
/// Tools › Preferences: the limits scripts run under.
#pragma once

#include <QDialog>

class QSettings;
class QComboBox;
class QSpinBox;

namespace mr::ui {

/// Edits the preferences kept in `QSettings`. Appearance: `Font:` (`ui/fontFamily`, first entry
/// "(skin default)"), `Size:` (0 = skin default, 6 to 24; `ui/fontSize`) and
/// `Highlight bodies up to:` (1 to 50 MB, default 2; `ui/highlightLimitMb`). Scripts: `Time limit
/// per script:` (1 to 300 s, default 5; `scripts/timeLimitMs`) and `Memory limit per script:` (8 to
/// 1024 MB, default 64; `scripts/memoryLimitMb`). OK saves, Cancel discards.
class PreferencesDialog : public QDialog {
    Q_OBJECT
  public:
    /// Shows the current limits from `settings` (which must outlive the dialog; null shows the
    /// defaults and saves nothing).
    explicit PreferencesDialog(QSettings* settings, QWidget* parent = nullptr);

    /// Destroys the dialog.
    ~PreferencesDialog() override;

    /// Writes the preferences to the settings, publishes the highlight limit, emits
    /// `appearanceChanged` and closes the dialog.
    void accept() override;

  signals:
    /// Emitted by `accept` after the font and highlight settings were saved, so the owner can
    /// re-apply them live.
    void appearanceChanged();

  private:
    QSettings* settings_;
    QSpinBox* timeLimit_;
    QSpinBox* memoryLimit_;
    QComboBox* fontFamily_;
    QSpinBox* fontSize_;
    QSpinBox* highlightLimit_;
};

} // namespace mr::ui
