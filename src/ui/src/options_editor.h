/// @file
/// Internal: the request options widget shared by the request's Options tab and the Properties
/// dialog.
#pragma once

#include "inherit_info.h"
#include "mr/core/model.h"
#include "variable_highlight.h"

#include <QWidget>
#include <array>
#include <functional>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QSpinBox;

namespace mr::ui {

/// One row per option, each with a "Use default" checkbox: ticked, the control is greyed, shows
/// what applies (inherited, else built in) and the option stays unset; unticked, the control
/// holds the value this item sets. The client certificate (file, key, passphrase) and the proxy
/// (mode, URL) are one option each.
class OptionsEditor : public QWidget {
    Q_OBJECT
  public:
    /// `collectionDir` is asked when a chosen certificate or key file is stored (relative to the
    /// collection when inside it); it may be empty.
    explicit OptionsEditor(std::function<QString()> collectionDir = {}, QWidget* parent = nullptr);

    /// Shows `options` without emitting `changed`.
    void setOptions(const core::Options& options);

    /// The options as edited; an option whose "Use default" box is ticked stays unset.
    [[nodiscard]] core::Options options() const;

    /// Sets what applies when an option is left to the default and where it comes from; refreshes
    /// the greyed values and the source labels. Does not emit `changed`.
    void setInherited(const InheritedSettings& inherited);

    /// Colours, explains and completes the `{{variables}}` of the proxy URL, client certificate,
    /// client key and key passphrase fields (see `attachVariableSupport`); the passphrase field
    /// is always masked, so every value it shows is too.
    void setVariableSupport(const VariableLookup& lookup, const VariableLister& lister);

    /// Recomputes the variable colours (after the variables changed).
    void refreshVariables();

    /// Uses `absolutePath` (from a file dialog) as the client certificate.
    void chooseClientCert(const QString& absolutePath);
    /// Uses `absolutePath` (from a file dialog) as the client key.
    void chooseClientKey(const QString& absolutePath);

  signals:
    /// The user changed an option.
    void changed();

  private:
    /// The widgets of one option.
    struct Group {
        QCheckBox* useDefault = nullptr;
        QLabel* source = nullptr;
        std::vector<QWidget*> controls;
    };
    enum Index : std::uint8_t { kRedirects, kTimeout, kTls, kCert, kProxy, kGroupCount };

    void showValues(const core::Options& values);
    void applyOptions(const core::Options& value);
    [[nodiscard]] core::Options groupOptions(Index group) const;
    static bool groupIsSet(const core::Options& options, Index group);
    static void copyGroup(core::Options& to, const core::Options& from, Index group);
    void refreshEnabled();
    void refreshSources();
    void browse(QLineEdit* target, const QString& title);

    std::function<QString()> collectionDir_;
    std::array<Group, kGroupCount> groups_;
    QCheckBox* followRedirects_;
    QSpinBox* timeout_;
    QCheckBox* verifyTls_;
    QLineEdit* cert_;
    QLineEdit* key_;
    QLineEdit* passphrase_;
    QComboBox* proxyMode_;
    QLineEdit* proxyUrl_;
    InheritedSettings inherited_;
    bool loading_ = false;
    bool proxyModeTouched_ = false;
    /// The own options as last shown: which fields were set (even empty) decides what is written.
    core::Options own_;
    /// What the user had typed in a group while its "Use default" box is ticked.
    std::array<std::optional<core::Options>, kGroupCount> held_;
};

} // namespace mr::ui
