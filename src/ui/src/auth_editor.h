/// @file
/// Internal: the auth settings widget shared by the request's Auth tab and the Properties dialog.
#pragma once

#include "inherit_info.h"
#include "mr/core/model.h"
#include "variable_highlight.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;

namespace mr::ui {

/// Kind selector (Inherit, No auth, Basic, Bearer token, API key) and the fields of the chosen
/// kind. Secret fields are masked until "Show" is ticked. With Inherit chosen a read-only line
/// says what is inherited and from where.
class AuthEditor : public QWidget {
    Q_OBJECT
  public:
    /// `allowInherit` is false for the collection, which has nothing above it to inherit from.
    explicit AuthEditor(bool allowInherit = true, QWidget* parent = nullptr);

    /// Shows `auth` without emitting `changed`.
    void setAuth(const core::Auth& auth);

    /// The auth as edited; only the fields of the chosen kind are filled.
    [[nodiscard]] core::Auth auth() const;

    /// Sets what Inherit resolves to (`authSource` names the folder or collection providing it)
    /// and refreshes the read-only line. Does not emit `changed`.
    void setInherited(const InheritedSettings& inherited);

    /// The text of the read-only inherit line.
    [[nodiscard]] QString inheritText() const;

    /// Colours, explains and completes the `{{variables}}` of the username, password, token, API
    /// key name and API key value fields (see `attachVariableSupport`); while a secret field is
    /// hidden every value it shows is masked.
    void setVariableSupport(const VariableLookup& lookup, const VariableLister& lister);

    /// Recomputes the variable colours (after the variables changed).
    void refreshVariables();

  signals:
    /// The user changed the kind or a field.
    void changed();

  private:
    void showKind();
    void updateInheritLine();
    void setRowVisible(QWidget* field, bool visible);

    QFormLayout* form_;
    QComboBox* kind_;
    QLabel* inheritLine_;
    QLineEdit* username_;
    QLineEdit* password_;
    QLineEdit* token_;
    QLineEdit* keyName_;
    QLineEdit* keyValue_;
    QComboBox* keyIn_;
    /// The OAuth 2.0 settings last set (kept unchanged until the OAuth 2.0 fields exist).
    core::OAuth2Settings oauth2_;
    QCheckBox* show_;
    InheritedSettings inherited_;
};

/// The label of an auth kind as the kind selector shows it ("Bearer token").
QString authKindLabel(core::AuthKind kind);

} // namespace mr::ui
