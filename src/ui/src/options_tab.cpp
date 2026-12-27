#include "body_tab.h"
#include "inherit_info.h"
#include "mr/core/model.h"
#include "options_editor.h"
#include "send_prepare.h"
#include "variable_completer.h"
#include "variable_highlight.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QString>
#include <array>
#include <cstddef>
#include <functional>
#include <limits>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

using detail::kDefaultTimeoutMs;
constexpr int kMaxTimeoutMs = std::numeric_limits<int>::max();

QString sourceText(const QString& source) {
    return source.isEmpty() ? "(built-in default)" : "(from " + source + ")";
}

} // namespace

OptionsEditor::OptionsEditor(std::function<QString()> collectionDir, QWidget* parent)
    : QWidget(parent), collectionDir_(std::move(collectionDir)),
      followRedirects_(new QCheckBox("Follow redirects")), timeout_(new QSpinBox),
      verifyTls_(new QCheckBox("Verify TLS certificates")), cert_(new QLineEdit),
      key_(new QLineEdit), passphrase_(new QLineEdit), proxyMode_(new QComboBox),
      proxyUrl_(new QLineEdit) {
    followRedirects_->setObjectName("optFollowRedirects");
    timeout_->setObjectName("optTimeout");
    timeout_->setRange(0, kMaxTimeoutMs);
    timeout_->setSingleStep(1000);
    timeout_->setSuffix(" ms");
    timeout_->setSpecialValueText("0 (no timeout)");
    verifyTls_->setObjectName("optVerifyTls");
    cert_->setObjectName("optClientCert");
    key_->setObjectName("optClientKey");
    passphrase_->setObjectName("optClientKeyPassphrase");
    passphrase_->setEchoMode(QLineEdit::Password);
    proxyMode_->setObjectName("optProxyMode");
    proxyMode_->addItem("System (environment variables)",
                        static_cast<int>(core::ProxyMode::System));
    proxyMode_->addItem("None", static_cast<int>(core::ProxyMode::None));
    proxyMode_->addItem("Manual", static_cast<int>(core::ProxyMode::Manual));
    proxyUrl_->setObjectName("optProxyUrl");
    proxyUrl_->setPlaceholderText("http://proxy.example:8080");

    auto* grid = new QGridLayout(this);
    const auto addGroup = [&](Index index, const QString& objectName, int row, int rowSpan,
                              std::vector<QWidget*> controls) {
        Group& group = groups_.at(index);
        group.useDefault = new QCheckBox("Use default");
        group.useDefault->setObjectName(objectName + "Default");
        group.source = new QLabel;
        group.source->setObjectName(objectName + "Source");
        group.source->setEnabled(false);
        group.controls = std::move(controls);
        grid->addWidget(group.useDefault, row, 2, rowSpan, 1, Qt::AlignTop);
        grid->addWidget(group.source, row, 3, rowSpan, 1, Qt::AlignTop);
        connect(group.useDefault, &QCheckBox::toggled, this, [this, index] {
            if (loading_) {
                return;
            }
            core::Options current = options();
            if (groups_.at(index).useDefault->isChecked()) {
                held_.at(index) = groupOptions(index); // keep what was typed, out of sight
            } else if (held_.at(index)) {
                copyGroup(current, *held_.at(index), index);
                held_.at(index).reset();
            }
            applyOptions(current); // greys the controls and shows what applies
            emit changed();
        });
    };
    // An edit with a Browse button beside it, in one cell.
    const auto fileRow = [&](QLineEdit* target, const QString& title, QPushButton*& browseButton) {
        auto* row = new QWidget;
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        browseButton = new QPushButton("Browse…");
        rowLayout->addWidget(target, 1);
        rowLayout->addWidget(browseButton);
        connect(browseButton, &QPushButton::clicked, this,
                [this, target, title] { browse(target, title); });
        return row;
    };
    QPushButton* certBrowse = nullptr;
    QPushButton* keyBrowse = nullptr;

    grid->addWidget(followRedirects_, 0, 0, 1, 2);
    addGroup(kRedirects, "optFollowRedirects", 0, 1, {followRedirects_});
    grid->addWidget(new QLabel("Timeout:"), 1, 0);
    grid->addWidget(timeout_, 1, 1);
    addGroup(kTimeout, "optTimeout", 1, 1, {timeout_});
    grid->addWidget(verifyTls_, 2, 0, 1, 2);
    addGroup(kTls, "optVerifyTls", 2, 1, {verifyTls_});
    grid->addWidget(new QLabel("Client certificate:"), 3, 0);
    grid->addWidget(fileRow(cert_, "Choose client certificate", certBrowse), 3, 1);
    grid->addWidget(new QLabel("Client key:"), 4, 0);
    grid->addWidget(fileRow(key_, "Choose client key", keyBrowse), 4, 1);
    grid->addWidget(new QLabel("Key passphrase:"), 5, 0);
    grid->addWidget(passphrase_, 5, 1);
    addGroup(kCert, "optClientCert", 3, 3, {cert_, key_, passphrase_, certBrowse, keyBrowse});
    grid->addWidget(new QLabel("Proxy:"), 6, 0);
    grid->addWidget(proxyMode_, 6, 1);
    grid->addWidget(new QLabel("Proxy URL:"), 7, 0);
    grid->addWidget(proxyUrl_, 7, 1);
    addGroup(kProxy, "optProxy", 6, 2, {proxyMode_, proxyUrl_});
    grid->setRowStretch(8, 1);
    grid->setColumnStretch(1, 1);

    connect(followRedirects_, &QCheckBox::toggled, this, &OptionsEditor::changed);
    connect(verifyTls_, &QCheckBox::toggled, this, &OptionsEditor::changed);
    connect(timeout_, &QSpinBox::valueChanged, this, &OptionsEditor::changed);
    for (QLineEdit* edit : {cert_, key_, passphrase_, proxyUrl_}) {
        connect(edit, &QLineEdit::textEdited, this, &OptionsEditor::changed);
    }
    connect(proxyMode_, &QComboBox::currentIndexChanged, this, [this] {
        proxyModeTouched_ = proxyModeTouched_ || !loading_;
        refreshEnabled();
        emit changed();
    });
    setOptions({});
}

void OptionsEditor::showValues(const core::Options& values) {
    followRedirects_->setChecked(values.followRedirects.value_or(true));
    timeout_->setValue(values.timeoutMs.value_or(kDefaultTimeoutMs));
    verifyTls_->setChecked(values.verifyTls.value_or(true));
    cert_->setText(QString::fromStdString(values.clientCert.value_or("")));
    key_->setText(QString::fromStdString(values.clientKey.value_or("")));
    passphrase_->setText(QString::fromStdString(values.clientKeyPassphrase.value_or("")));
    proxyMode_->setCurrentIndex(
        proxyMode_->findData(static_cast<int>(values.proxy.value_or(core::ProxyMode::System))));
    proxyUrl_->setText(QString::fromStdString(values.proxyUrl.value_or("")));
}

bool OptionsEditor::groupIsSet(const core::Options& o, Index group) {
    switch (group) {
    case kRedirects:
        return o.followRedirects.has_value();
    case kTimeout:
        return o.timeoutMs.has_value();
    case kTls:
        return o.verifyTls.has_value();
    case kCert:
        return o.clientCert || o.clientKey || o.clientKeyPassphrase;
    case kProxy:
        return o.proxy || o.proxyUrl;
    case kGroupCount:
        break;
    }
    return false;
}

void OptionsEditor::copyGroup(core::Options& to, const core::Options& from, Index group) {
    switch (group) {
    case kRedirects:
        to.followRedirects = from.followRedirects;
        break;
    case kTimeout:
        to.timeoutMs = from.timeoutMs;
        break;
    case kTls:
        to.verifyTls = from.verifyTls;
        break;
    case kCert:
        to.clientCert = from.clientCert;
        to.clientKey = from.clientKey;
        to.clientKeyPassphrase = from.clientKeyPassphrase;
        break;
    case kProxy:
        to.proxy = from.proxy;
        to.proxyUrl = from.proxyUrl;
        break;
    case kGroupCount:
        break;
    }
}

void OptionsEditor::setOptions(const core::Options& value) {
    held_ = {};
    applyOptions(value);
}

void OptionsEditor::applyOptions(const core::Options& value) {
    const QSignalBlocker blocker(this);
    loading_ = true;
    own_ = value;
    proxyModeTouched_ = false;
    core::Options shown = inherited_.options;
    for (int i = 0; i < kGroupCount; ++i) {
        const auto group = static_cast<Index>(i);
        const bool set = groupIsSet(value, group);
        groups_.at(group).useDefault->setChecked(!set);
        if (set) {
            copyGroup(shown, value, group);
        }
    }
    showValues(shown);
    refreshEnabled();
    refreshSources();
    loading_ = false;
}

core::Options OptionsEditor::groupOptions(Index group) const {
    core::Options out;
    switch (group) {
    case kRedirects:
        out.followRedirects = followRedirects_->isChecked();
        break;
    case kTimeout:
        out.timeoutMs = timeout_->value();
        break;
    case kTls:
        out.verifyTls = verifyTls_->isChecked();
        break;
    case kCert:
        // Fields the item already had (even empty) stay; others appear once they have text. A new
        // group sets at least the certificate, which overrides an inherited one.
        if (!cert_->text().isEmpty() || own_.clientCert ||
            (!own_.clientKey && !own_.clientKeyPassphrase)) {
            out.clientCert = cert_->text().toStdString();
        }
        if (!key_->text().isEmpty() || own_.clientKey) {
            out.clientKey = key_->text().toStdString();
        }
        if (!passphrase_->text().isEmpty() || own_.clientKeyPassphrase) {
            out.clientKeyPassphrase = passphrase_->text().toStdString();
        }
        break;
    case kProxy:
        if (own_.proxy || !own_.proxyUrl || proxyModeTouched_) {
            out.proxy = static_cast<core::ProxyMode>(proxyMode_->currentData().toInt());
        }
        if (!proxyUrl_->text().trimmed().isEmpty() || own_.proxyUrl) {
            out.proxyUrl = proxyUrl_->text().trimmed().toStdString();
        }
        break;
    case kGroupCount:
        break;
    }
    return out;
}

core::Options OptionsEditor::options() const {
    core::Options out;
    for (int i = 0; i < kGroupCount; ++i) {
        const auto group = static_cast<Index>(i);
        if (!groups_.at(group).useDefault->isChecked()) {
            copyGroup(out, groupOptions(group), group);
        }
    }
    return out;
}

void OptionsEditor::setInherited(const InheritedSettings& inherited) {
    const QSignalBlocker blocker(this);
    const core::Options current = options();
    inherited_ = inherited;
    applyOptions(current);
}

void OptionsEditor::refreshEnabled() {
    for (const Group& group : groups_) {
        for (QWidget* control : group.controls) {
            control->setEnabled(!group.useDefault->isChecked());
        }
    }
    const bool manual =
        static_cast<core::ProxyMode>(proxyMode_->currentData().toInt()) == core::ProxyMode::Manual;
    proxyUrl_->setEnabled(!groups_.at(kProxy).useDefault->isChecked() && manual);
}

void OptionsEditor::refreshSources() {
    const OptionSources& s = inherited_.optionSources;
    const std::array<QString, kGroupCount> names = {s.followRedirects, s.timeout, s.verifyTls,
                                                    s.clientCert, s.proxy};
    for (std::size_t i = 0; i < groups_.size(); ++i) {
        groups_.at(i).source->setText(sourceText(names.at(i)));
    }
}

void OptionsEditor::setVariableSupport(const VariableLookup& lookup, const VariableLister& lister) {
    for (QLineEdit* edit : {proxyUrl_, cert_, key_, passphrase_}) {
        attachVariableSupport(edit, lookup, lister);
    }
}

void OptionsEditor::refreshVariables() {
    for (UrlVariableHighlighter* highlighter : findChildren<UrlVariableHighlighter*>()) {
        highlighter->refresh();
    }
}

void OptionsEditor::chooseClientCert(const QString& absolutePath) {
    cert_->setText(storedFilePath(absolutePath, collectionDir_ ? collectionDir_() : QString()));
    emit changed();
}

void OptionsEditor::chooseClientKey(const QString& absolutePath) {
    key_->setText(storedFilePath(absolutePath, collectionDir_ ? collectionDir_() : QString()));
    emit changed();
}

void OptionsEditor::browse(QLineEdit* target, const QString& title) {
    const QString path =
        QFileDialog::getOpenFileName(this, title, collectionDir_ ? collectionDir_() : QString());
    if (path.isEmpty()) {
        return;
    }
    if (target == cert_) {
        chooseClientCert(path);
    } else {
        chooseClientKey(path);
    }
}

} // namespace mr::ui
