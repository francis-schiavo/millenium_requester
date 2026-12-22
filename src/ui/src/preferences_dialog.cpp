#include "mr/ui/preferences_dialog.h"

#include "collection_wiring_scripts.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QSettings>
#include <QSpinBox>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cstddef>

namespace mr::ui {

PreferencesDialog::PreferencesDialog(QSettings* settings, QWidget* parent)
    : QDialog(parent), settings_(settings), timeLimit_(new QSpinBox), memoryLimit_(new QSpinBox) {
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

    auto* group = new QGroupBox("Scripts");
    auto* form = new QFormLayout(group);
    form->addRow("Time limit per script:", timeLimit_);
    form->addRow("Memory limit per script:", memoryLimit_);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, &PreferencesDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(group);
    layout->addWidget(buttons);
}

PreferencesDialog::~PreferencesDialog() = default;

void PreferencesDialog::accept() {
    if (settings_ != nullptr) {
        settings_->setValue("scripts/timeLimitMs", timeLimit_->value() * 1000);
        settings_->setValue("scripts/memoryLimitMb", memoryLimit_->value());
    }
    QDialog::accept();
}

} // namespace mr::ui
