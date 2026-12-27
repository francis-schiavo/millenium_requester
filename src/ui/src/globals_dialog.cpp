#include "mr/core/environment.h"
#include "mr/storage/app_data.h"
#include "mr/ui/environment_editor.h"
#include "variable_table.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>

namespace mr::ui {

GlobalsDialog::GlobalsDialog(const core::Globals& globals, std::filesystem::path file,
                             QWidget* parent, std::function<core::Globals()> live)
    : QDialog(parent), file_(std::move(file)), original_(globals), live_(std::move(live)),
      table_(new VariableTable), error_(new QLabel) {
    setObjectName("globalsDialog");
    setWindowTitle("Globals");
    table_->setObjectName("variableTable");
    table_->setScopeName("Globals");
    table_->load(globals.variables, globals.current);
    error_->setObjectName("editorError");
    error_->setStyleSheet("color: #c00000");
    error_->setWordWrap(true);
    auto* show = new QCheckBox("Show values");
    show->setObjectName("showSecrets");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
                                         QDialogButtonBox::Apply);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel("Global variables (available in every request):"));
    layout->addWidget(table_, 1);
    layout->addWidget(show);
    layout->addWidget(error_);
    layout->addWidget(buttons);
    resize(620, 420);
    connect(show, &QCheckBox::toggled, table_, &VariableTable::setShowSecrets);
    connect(buttons, &QDialogButtonBox::accepted, this, &GlobalsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            [this] { apply(); });
    connect(table_, &VariableTable::edited, this, [this] { error_->clear(); });
    // Globals refused at load (unparseable, or a name that is not snake_case) are never saved
    // over: say why up front; saveGlobals refuses the write.
    std::string loadError;
    storage::loadGlobals(file_, loadError);
    error_->setText(QString::fromStdString(loadError));
}

GlobalsDialog::~GlobalsDialog() = default;

bool GlobalsDialog::apply() {
    if (const QString p = table_->problem(); !p.isEmpty()) {
        error_->setText(p);
        return false;
    }
    // Start from the globals as they are now and apply only what the user changed in the table
    // (against the copy it was loaded from): a value a script set meanwhile survives.
    core::Globals result = live_ ? live_() : original_;
    result.variables = table_->variables();
    const core::LocalValues shown = table_->currentValues();
    for (const auto& [name, before] : original_.current) {
        const auto now = shown.find(name);
        if (now == shown.end()) {
            result.current.erase(name); // the user cleared or deleted it
        } else if (now->second != before) {
            result.current[name] = now->second;
        }
    }
    for (const auto& [name, value] : shown) {
        if (!original_.current.contains(name)) {
            result.current[name] = value; // the user typed a new value
        }
    }
    std::string error;
    if (!storage::saveGlobals(file_, result, error)) {
        error_->setText(
            QString::fromStdString(error.empty() ? "Could not save the globals" : error));
        return false;
    }
    error_->clear();
    original_ = result;
    table_->load(result.variables, result.current);
    emit saved(result);
    return true;
}

void GlobalsDialog::accept() {
    if (apply()) {
        QDialog::accept();
    }
}

} // namespace mr::ui
