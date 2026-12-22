/// @file
/// Tools › Preferences: the limits scripts run under.
#pragma once

#include <QDialog>

class QSettings;
class QSpinBox;

namespace mr::ui {

/// Edits the script limits kept in `QSettings`: `Time limit per script:` (1 to 300 s, default 5;
/// `scripts/timeLimitMs`) and `Memory limit per script:` (8 to 1024 MB, default 64;
/// `scripts/memoryLimitMb`). OK saves, Cancel discards.
class PreferencesDialog : public QDialog {
    Q_OBJECT
  public:
    /// Shows the current limits from `settings` (which must outlive the dialog; null shows the
    /// defaults and saves nothing).
    explicit PreferencesDialog(QSettings* settings, QWidget* parent = nullptr);

    /// Destroys the dialog.
    ~PreferencesDialog() override;

    /// Writes the limits to the settings and closes the dialog.
    void accept() override;

  private:
    QSettings* settings_;
    QSpinBox* timeLimit_;
    QSpinBox* memoryLimit_;
};

} // namespace mr::ui
