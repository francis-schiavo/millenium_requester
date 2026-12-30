#include "mr/ui/preferences_dialog.h"

#include "collection_wiring_scripts.h"
#include "manual_window.h"
#include "mock_controller.h"
#include "mr/http/mock_server.h"
#include "mr/scripting/script.h"
#include "mr/ui/appearance.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>
#include <chrono>
#include <cstddef>

namespace mr::ui {

PreferencesDialog::PreferencesDialog(QSettings* settings, QWidget* parent)
    : QDialog(parent), settings_(settings), timeLimit_(new QSpinBox), memoryLimit_(new QSpinBox),
      fontFamily_(new QFontComboBox), fontSize_(new QSpinBox), highlightLimit_(new QSpinBox),
      mockPort_(new QSpinBox), allowAgentSend_(new QCheckBox("Let AI agents send requests")) {
    setHelpTopic(this, QStringLiteral("10-skins-and-preferences.md"));
    setObjectName("preferencesDialog");
    setWindowTitle("Preferences");
    // The same reader as Send, so the dialog shows what scripts will really run under.
    const scripting::ScriptLimits limits = detail::scriptLimits(settings);
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(limits.wallTime).count();
    const auto megabytes = limits.memoryBytes / (std::size_t{1024} * 1024);

    timeLimit_->setObjectName("timeLimitSpin");
    timeLimit_->setRange(1, 300);
    timeLimit_->setSuffix(" s");
    timeLimit_->setValue(static_cast<int>(std::clamp<long long>(seconds, 1, 300)));
    memoryLimit_->setObjectName("memoryLimitSpin");
    memoryLimit_->setRange(8, 1024);
    memoryLimit_->setSuffix(" MB");
    memoryLimit_->setValue(static_cast<int>(std::clamp<unsigned long long>(megabytes, 8, 1024)));

    fontFamily_->setObjectName("fontFamilyCombo");
    fontFamily_->insertItem(0, "(skin default)");
    fontSize_->setObjectName("fontSizeSpin");
    fontSize_->setRange(0, 24);
    fontSize_->setSpecialValueText("(skin default)");
    highlightLimit_->setObjectName("highlightLimitMb");
    highlightLimit_->setRange(1, 8);
    highlightLimit_->setToolTip(
        "Larger bodies are shown without highlighting or pretty printing "
        "until you press Highlight anyway. Bodies are displayed up to 8 MB.");
    highlightLimit_->setSuffix(" MB");
    mockPort_->setObjectName("mockPortSpin");
    mockPort_->setRange(detail::kMockMinPort, detail::kMockMaxPort);
    mockPort_->setToolTip("Used the next time you start Tools › Mock Server");
    mockPort_->setValue(settings != nullptr ? detail::mockServerPort(*settings)
                                            : http::kMockDefaultPort);
    if (settings != nullptr) {
        const int family = fontFamily_->findText(settings->value(kFontFamilyKey, "").toString());
        fontFamily_->setCurrentIndex(std::max(family, 0));
        fontSize_->setValue(std::clamp(settings->value(kFontSizeKey, 0).toInt(), 0, 24));
        highlightLimit_->setValue(
            static_cast<int>(highlightLimitBytes(*settings) / (std::size_t{1024} * 1024)));
    } else {
        fontFamily_->setCurrentIndex(0);
        highlightLimit_->setValue(2);
    }

    auto* appearance = new QGroupBox("Appearance");
    auto* appearanceForm = new QFormLayout(appearance);
    appearanceForm->addRow("Font:", fontFamily_);
    appearanceForm->addRow("Size:", fontSize_);
    appearanceForm->addRow("Highlight bodies up to:", highlightLimit_);

    auto* group = new QGroupBox("Scripts");
    auto* form = new QFormLayout(group);
    form->addRow("Time limit per script:", timeLimit_);
    form->addRow("Memory limit per script:", memoryLimit_);
    auto* mock = new QGroupBox("Mock server");
    auto* mockForm = new QFormLayout(mock);
    mockForm->addRow("Mock server port:", mockPort_);
    allowAgentSend_->setObjectName("allowAgentSend");
    allowAgentSend_->setChecked(settings != nullptr &&
                                settings->value(kAllowAgentSendKey, false).toBool());
    auto* agentWarning = new QLabel("The agent sees responses and everything your scripts print, "
                                    "including any secret they print.");
    agentWarning->setObjectName("allowAgentSendWarning");
    agentWarning->setWordWrap(true);
    auto* agents = new QGroupBox("AI agents (MCP)");
    auto* agentsLayout = new QVBoxLayout(agents);
    agentsLayout->addWidget(allowAgentSend_);
    agentsLayout->addWidget(agentWarning);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(appearance);
    layout->addWidget(group);
    layout->addWidget(mock);
    layout->addWidget(agents);
    layout->addWidget(buttons);
}

PreferencesDialog::~PreferencesDialog() = default;

void PreferencesDialog::accept() {
    if (settings_ != nullptr) {
        settings_->setValue("scripts/timeLimitMs", timeLimit_->value() * 1000);
        settings_->setValue("scripts/memoryLimitMb", memoryLimit_->value());
        settings_->setValue(kFontFamilyKey, fontFamily_->currentIndex() <= 0
                                                ? QString()
                                                : fontFamily_->currentText());
        settings_->setValue(kFontSizeKey, fontSize_->value());
        settings_->setValue(kHighlightLimitKey, highlightLimit_->value());
        settings_->setValue(detail::kMockPortKey, mockPort_->value());
        settings_->setValue(kAllowAgentSendKey, allowAgentSend_->isChecked());
        applyHighlightLimit(*qApp, *settings_);
        emit appearanceChanged();
    }
    QDialog::accept();
}

} // namespace mr::ui
