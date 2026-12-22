/// @file
/// The Cookies dialog: the jar of one collection and environment.
#pragma once

#include <QDialog>
#include <QString>

class QTableWidget;

namespace mr::ui {

class CookieJars;

/// Lists the cookies of one jar (`Domain`, `Path`, `Name`, `Value`, `Expires`, `Secure`) and
/// lets the user delete the selected ones or clear the jar. Follows changes of the jar made by
/// requests while it is open. `jars` must outlive the dialog.
class CookiesDialog : public QDialog {
    Q_OBJECT
  public:
    /// Shows the jar of `collectionKey` (empty: the scratch jar) under `envSlug` (empty: none);
    /// `scopeLabel` names them in the title.
    CookiesDialog(CookieJars* jars, QString collectionKey, QString envSlug,
                  const QString& scopeLabel, QWidget* parent = nullptr);

    /// Deletes the selected rows' cookies.
    void deleteSelected();

    /// Removes every cookie of the jar.
    void clearAll();

    /// Rebuilds the table from the jar.
    void refresh();

  private:
    CookieJars* jars_;
    QString collectionKey_;
    QString envSlug_;
    QTableWidget* table_;
};

} // namespace mr::ui
