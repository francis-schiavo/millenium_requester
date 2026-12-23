#include "auth_editor.h"
#include "variable_completer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>
#include <array>

namespace mr::ui {

namespace {

constexpr std::array<core::AuthKind, 6> kKinds = {core::AuthKind::Inherit, core::AuthKind::None,
                                                  core::AuthKind::Basic,   core::AuthKind::Bearer,
                                                  core::AuthKind::ApiKey,  core::AuthKind::OAuth2};

QLineEdit* makeField(const QString& objectName, bool secret) {
    auto* edit = new QLineEdit;
    edit->setObjectName(objectName);
    if (secret) {
        edit->setEchoMode(QLineEdit::Password);
    }
    return edit;
}

} // namespace

QString authKindLabel(core::AuthKind kind) {
    switch (kind) {
    case core::AuthKind::Inherit:
        return "Inherit";
    case core::AuthKind::None:
        return "No auth";
    case core::AuthKind::Basic:
        return "Basic";
    case core::AuthKind::Bearer:
        return "Bearer token";
    case core::AuthKind::ApiKey:
        return "API key";
    case core::AuthKind::OAuth2:
        return "OAuth 2.0";
    }
    return {};
}

AuthEditor::AuthEditor(bool allowInherit, QWidget* parent)
    : QWidget(parent), form_(new QFormLayout), kind_(new QComboBox), inheritLine_(new QLabel),
      username_(makeField("authUsername", false)), password_(makeField("authPassword", true)),
      token_(makeField("authToken", true)), keyName_(makeField("authKeyName", false)),
      keyValue_(makeField("authKeyValue", true)), keyIn_(new QComboBox),
      show_(new QCheckBox("Show")) {
    kind_->setObjectName("authKind");
    for (const core::AuthKind kind : kKinds) {
        if (kind != core::AuthKind::Inherit || allowInherit) {
            kind_->addItem(authKindLabel(kind), static_cast<int>(kind));
        }
    }
    inheritLine_->setObjectName("authInheritLine");
    inheritLine_->setEnabled(false); // greyed, read-only
    keyIn_->setObjectName("authKeyIn");
    keyIn_->addItem("Header", static_cast<int>(core::ApiKeyIn::Header));
    keyIn_->addItem("Query parameter", static_cast<int>(core::ApiKeyIn::Query));
    show_->setObjectName("authShowSecrets");

    form_->addRow("Type:", kind_);
    form_->addRow(inheritLine_);
    form_->addRow("Username:", username_);
    form_->addRow("Password:", password_);
    form_->addRow("Token:", token_);
    form_->addRow("Key name:", keyName_);
    form_->addRow("Key value:", keyValue_);
    form_->addRow("Add to:", keyIn_);
    form_->addRow(QString(), show_);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(form_);
    layout->addStretch(1);

    connect(kind_, &QComboBox::currentIndexChanged, this, [this] {
        showKind();
        emit changed();
    });
    // Picking the entry that is already shown changes no index but is still the user's choice.
    connect(kind_, &QComboBox::activated, this, &AuthEditor::changed);
    connect(show_, &QCheckBox::toggled, this, [this](bool on) {
        for (QLineEdit* edit : {password_, token_, keyValue_}) {
            edit->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
        }
    });
    for (QLineEdit* edit : {username_, password_, token_, keyName_, keyValue_}) {
        connect(edit, &QLineEdit::textEdited, this, &AuthEditor::changed);
    }
    connect(keyIn_, &QComboBox::currentIndexChanged, this, &AuthEditor::changed);
    showKind();
}

void AuthEditor::setRowVisible(QWidget* field, bool visible) {
    form_->setRowVisible(field, visible);
}

void AuthEditor::showKind() {
    const core::AuthKind kind = auth().kind;
    setRowVisible(inheritLine_, kind == core::AuthKind::Inherit);
    setRowVisible(username_, kind == core::AuthKind::Basic);
    setRowVisible(password_, kind == core::AuthKind::Basic);
    setRowVisible(token_, kind == core::AuthKind::Bearer);
    setRowVisible(keyName_, kind == core::AuthKind::ApiKey);
    setRowVisible(keyValue_, kind == core::AuthKind::ApiKey);
    setRowVisible(keyIn_, kind == core::AuthKind::ApiKey);
    const bool secrets = kind == core::AuthKind::Basic || kind == core::AuthKind::Bearer ||
                         kind == core::AuthKind::ApiKey;
    setRowVisible(show_, secrets);
}

void AuthEditor::setAuth(const core::Auth& value) {
    const QSignalBlocker blocker(this); // every child signal only feeds `changed`
    const int index = kind_->findData(static_cast<int>(value.kind));
    kind_->setCurrentIndex(index >= 0 ? index : 0);
    keyIn_->setCurrentIndex(keyIn_->findData(static_cast<int>(value.in)));
    username_->setText(QString::fromStdString(value.username));
    password_->setText(QString::fromStdString(value.password));
    token_->setText(QString::fromStdString(value.token));
    keyName_->setText(QString::fromStdString(value.keyName));
    keyValue_->setText(QString::fromStdString(value.keyValue));
    oauth2_ = value.oauth2;
    showKind();
}

core::Auth AuthEditor::auth() const {
    core::Auth result;
    result.kind = static_cast<core::AuthKind>(kind_->currentData().toInt());
    switch (result.kind) {
    case core::AuthKind::Basic:
        result.username = username_->text().toStdString();
        result.password = password_->text().toStdString();
        break;
    case core::AuthKind::Bearer:
        result.token = token_->text().toStdString();
        break;
    case core::AuthKind::ApiKey:
        result.keyName = keyName_->text().toStdString();
        result.keyValue = keyValue_->text().toStdString();
        result.in = static_cast<core::ApiKeyIn>(keyIn_->currentData().toInt());
        break;
    case core::AuthKind::OAuth2:
        result.oauth2 = oauth2_; // kept as set: the OAuth 2.0 form is not built yet
        break;
    case core::AuthKind::Inherit:
    case core::AuthKind::None:
        break;
    }
    return result;
}

void AuthEditor::setInherited(const InheritedSettings& inherited) {
    inherited_ = inherited;
    updateInheritLine();
}

QString AuthEditor::inheritText() const { return inheritLine_->text(); }

void AuthEditor::setVariableSupport(const VariableLookup& lookup, const VariableLister& lister) {
    for (QLineEdit* edit : {username_, password_, token_, keyName_, keyValue_}) {
        attachVariableSupport(edit, lookup, lister);
    }
}

void AuthEditor::refreshVariables() {
    for (UrlVariableHighlighter* highlighter : findChildren<UrlVariableHighlighter*>()) {
        highlighter->refresh();
    }
}

void AuthEditor::updateInheritLine() {
    if (inherited_.authSource.isEmpty()) {
        inheritLine_->setText("Nothing to inherit: no auth");
        return;
    }
    inheritLine_->setText(QString("Using %1 from %2")
                              .arg(authKindLabel(inherited_.auth.kind), inherited_.authSource));
}

} // namespace mr::ui
