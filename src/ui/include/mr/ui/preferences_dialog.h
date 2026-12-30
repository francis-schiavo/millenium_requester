/// @file
/// Tools › Preferences: appearance, the limits scripts run under and the mock server port.
#pragma once

#include <QDialog>

class QSettings;
class QCheckBox;
class QComboBox;
class QSpinBox;

namespace mr::ui {

/// `QSettings` key of Preferences › Let AI agents send requests (bool, default false): whether the
/// MCP server (`--mcp`) may send requests and run folders.
inline constexpr auto kAllowAgentSendKey = "mcp/allowSend";

/// Edits the preferences kept in `QSettings`. Appearance: `Font:` (`ui/fontFamily`, first entry
/// "(skin default)"), `Size:` (0 = skin default, 6 to 24; `ui/fontSize`) and
/// `Highlight bodies up to:` (1 to 8 MB, default 2; `ui/highlightLimitMb`). Scripts: `Time limit
/// per script:` (1 to 300 s, default 5; `scripts/timeLimitMs`) and `Memory limit per script:` (8 to
/// 1024 MB, default 64; `scripts/memoryLimitMb`). Mock server: `Mock server port:` (1024 to 65535,
/// default 8086; `mock/port`; used at the next start). OK saves, Cancel discards.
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
    QSpinBox* mockPort_;
    QCheckBox* allowAgentSend_;
};

} // namespace mr::ui
