#include "mr/ui/environment_editor.h"

#include "manual_window.h"
#include "mr/core/environment.h"
#include "mr/core/variables.h"
#include "mr/ui/collection_session.h"
#include "variable_table.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

/// The first duplicated name in `variables`, or an empty string.
QString duplicateName(const std::vector<core::Variable>& variables) {
    std::set<std::string> seen;
    for (const core::Variable& v : variables) {
        if (!seen.insert(v.name).second) {
            return QString::fromStdString(v.name);
        }
    }
    return {};
}

/// The first name in `draft` (declared or current) that is not snake_case, or an empty string.
QString badName(const auto& draft) {
    for (const core::Variable& v : draft.variables) {
        if (!core::isValidVariableName(v.name)) {
            return QString::fromStdString(v.name);
        }
    }
    for (const auto& entry : draft.current) {
        if (!core::isValidVariableName(entry.first)) {
            return QString::fromStdString(entry.first);
        }
    }
    return {};
}

QPushButton* makeButton(const QString& text) { return new QPushButton(text); }

} // namespace

EnvironmentEditor::EnvironmentEditor(CollectionSession* session, QWidget* parent)
    : QDialog(parent), session_(session), list_(new QListWidget), table_(new VariableTable),
      error_(new QLabel) {
    setHelpTopic(this, QStringLiteral("04-variables-and-environments.md"));
    setObjectName("environmentEditor");
    setWindowTitle("Environments");
    list_->setObjectName("environmentList");
    table_->setObjectName("variableTable");
    error_->setObjectName("editorError");
    error_->setStyleSheet("color: #c00000");
    error_->setWordWrap(true);

    auto* newButton = makeButton("&New…");
    newButton->setObjectName("newEnvironmentButton");
    auto* renameButton = makeButton("&Rename…");
    renameButton->setObjectName("renameEnvironmentButton");
    auto* duplicateButton = makeButton("D&uplicate");
    duplicateButton->setObjectName("duplicateEnvironmentButton");
    auto* deleteButton = makeButton("&Delete");
    deleteButton->setObjectName("deleteEnvironmentButton");
    auto* show = new QCheckBox("Show values");
    show->setObjectName("showSecrets");
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel |
                                         QDialogButtonBox::Apply);
    buttons->setObjectName("editorButtons");

    auto* left = new QVBoxLayout;
    left->addWidget(list_, 1);
    for (QPushButton* b : {newButton, renameButton, duplicateButton, deleteButton}) {
        left->addWidget(b);
    }
    auto* right = new QVBoxLayout;
    right->addWidget(table_, 1);
    right->addWidget(show);
    auto* columns = new QHBoxLayout;
    columns->addLayout(left, 1);
    columns->addLayout(right, 3);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(columns, 1);
    layout->addWidget(error_);
    layout->addWidget(buttons);
    resize(760, 460);

    connect(newButton, &QPushButton::clicked, this, &EnvironmentEditor::askNew);
    connect(renameButton, &QPushButton::clicked, this, &EnvironmentEditor::askRename);
    connect(duplicateButton, &QPushButton::clicked, this, [this] { duplicateSelected(); });
    connect(deleteButton, &QPushButton::clicked, this, &EnvironmentEditor::askDelete);
    connect(show, &QCheckBox::toggled, table_, &VariableTable::setShowSecrets);
    connect(buttons, &QDialogButtonBox::accepted, this, &EnvironmentEditor::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this,
            [this] { apply(); });
    connect(list_, &QListWidget::currentRowChanged, this, &EnvironmentEditor::onSelectionChanged);
    connect(table_, &VariableTable::edited, this, [this] { setError({}); });
    connect(session, &CollectionSession::environmentsChanged, this,
            &EnvironmentEditor::onSessionChanged);
    // The collection was closed: nothing left to edit.
    connect(session, &QObject::destroyed, this, [this] { reject(); });
    refresh();
}

EnvironmentEditor::~EnvironmentEditor() = default;

std::vector<std::string> EnvironmentEditor::keys() const {
    std::vector<std::string> out{""};
    if (!session_.isNull()) {
        for (const core::Environment& env : session_->collection().environments) {
            out.push_back(env.slug);
        }
    }
    return out;
}

EnvironmentEditor::Draft EnvironmentEditor::sessionDraft(const std::string& key) const {
    Draft d;
    if (key.empty()) {
        d.variables = session_->collection().variables;
        d.current = session_->localState().collection;
    } else {
        for (const core::Environment& env : session_->collection().environments) {
            if (env.slug == key) {
                d.variables = env.variables;
            }
        }
        const auto it = session_->localState().environments.find(key);
        if (it != session_->localState().environments.end()) {
            d.current = it->second;
        }
    }
    d.baseVariables = d.variables;
    d.baseCurrent = d.current;
    return d;
}

void EnvironmentEditor::commitShown() {
    const auto it = drafts_.find(shown_);
    if (it == drafts_.end()) {
        return;
    }
    // The table shows every current value (undeclared ones as local-only rows).
    core::LocalValues merged = table_->currentValues();
    it->second.variables = table_->variables();
    it->second.current = std::move(merged);
}

void EnvironmentEditor::showDraft() {
    const auto it = drafts_.find(shown_);
    if (it != drafts_.end()) {
        table_->load(it->second.variables, it->second.current);
    } else {
        table_->load({}, {});
    }
}

void EnvironmentEditor::mergeInto(Draft& fresh, const Draft& old, QStringList& conflicts) {
    // Declared variables, per variable: a change made on one side only is kept; one made on both
    // sides keeps the disk's version and is reported.
    if (old.variables != old.baseVariables && fresh.variables != old.baseVariables) {
        const auto find = [](const std::vector<core::Variable>& list,
                             const std::string& name) -> const core::Variable* {
            const auto it = std::ranges::find(list, name, &core::Variable::name);
            return it == list.end() ? nullptr : &*it;
        };
        const auto same = [](const core::Variable* a, const core::Variable* b) {
            return (a == nullptr && b == nullptr) || (a != nullptr && b != nullptr && *a == *b);
        };
        std::vector<core::Variable> merged;
        for (const core::Variable& theirs : fresh.variables) {
            const core::Variable* base = find(old.baseVariables, theirs.name);
            const core::Variable* mine = find(old.variables, theirs.name);
            if (same(mine, base) || same(mine, &theirs)) {
                merged.push_back(theirs); // untouched here, or both sides agree
            } else if (same(&theirs, base)) {
                if (mine != nullptr) {
                    merged.push_back(*mine);
                }
            } else {
                conflicts << QString::fromStdString(theirs.name);
                merged.push_back(theirs);
            }
        }
        for (const core::Variable& mine : old.variables) {
            if (find(fresh.variables, mine.name) != nullptr) {
                continue;
            }
            const core::Variable* base = find(old.baseVariables, mine.name);
            if (base == nullptr) {
                merged.push_back(mine); // added here
            } else if (!same(&mine, base)) {
                conflicts << QString::fromStdString(mine.name); // changed here, deleted there
            }
        }
        fresh.variables = std::move(merged);
    } else if (old.variables != old.baseVariables) {
        fresh.variables = old.variables;
    }
    // Current values (a send or run writes them): per name, an edit made here wins, anything
    // else follows the disk.
    std::set<std::string, std::less<>> names;
    for (const core::LocalValues* values :
         std::array<const core::LocalValues*, 3>{&old.current, &old.baseCurrent, &fresh.current}) {
        for (const auto& entry : *values) {
            names.insert(entry.first);
        }
    }
    for (const std::string& name : names) {
        const auto mine = old.current.find(name);
        const auto base = old.baseCurrent.find(name);
        const bool hasMine = mine != old.current.end();
        const bool hasBase = base != old.baseCurrent.end();
        const bool edited = hasMine != hasBase || (hasMine && mine->second != base->second);
        if (!edited) {
            continue;
        }
        if (hasMine) {
            fresh.current[name] = mine->second;
        } else {
            fresh.current.erase(name);
        }
    }
}

void EnvironmentEditor::refresh() {
    if (session_.isNull()) {
        return;
    }
    commitShown();
    const std::vector<std::string> all = keys();
    // A list whose content on disk changed is replaced as a whole; an unchanged one keeps its
    // draft.
    std::map<std::string, Draft> next;
    QStringList discarded;
    QStringList deleted;
    for (const auto& [key, draft] : drafts_) {
        if (!ownChange_ && std::ranges::find(all, key) == all.end() &&
            (draft.variables != draft.baseVariables || draft.current != draft.baseCurrent)) {
            deleted << shownNames_.value(QString::fromStdString(key), QString::fromStdString(key));
        }
    }
    for (const std::string& key : all) {
        Draft fresh = sessionDraft(key);
        const auto old = drafts_.find(key);
        if (old != drafts_.end() && old->second.baseVariables == fresh.baseVariables &&
            old->second.baseCurrent == fresh.baseCurrent) {
            next[key] = std::move(old->second);
            continue;
        }
        if (old != drafts_.end()) {
            QStringList conflicts;
            mergeInto(fresh, old->second, conflicts);
            if (!conflicts.isEmpty()) {
                discarded << listName(key) + " changed on disk; your unsaved edits to " +
                                 conflicts.join(", ") + " were discarded";
            }
        }
        next[key] = std::move(fresh);
    }
    drafts_ = std::move(next);
    if (!drafts_.contains(shown_)) {
        shown_.clear();
    }

    refreshing_ = true;
    {
        const QSignalBlocker blocker(list_);
        list_->clear();
        shownNames_.clear();
        auto* collectionItem = new QListWidgetItem("Collection variables");
        collectionItem->setData(Qt::UserRole, QString());
        list_->addItem(collectionItem);
        for (const core::Environment& env : session_->collection().environments) {
            auto* item = new QListWidgetItem(QString::fromStdString(env.name));
            item->setData(Qt::UserRole, QString::fromStdString(env.slug));
            list_->addItem(item);
            shownNames_.insert(QString::fromStdString(env.slug), QString::fromStdString(env.name));
        }
        const int row = static_cast<int>(std::ranges::find(all, shown_) - all.begin());
        list_->setCurrentRow(row);
    }
    showDraft();
    refreshing_ = false;
    updateButtons();
    QStringList messages;
    if (!deleted.isEmpty()) {
        messages << deleted.join(", ") +
                        " was deleted on disk; your unsaved edits to it were discarded";
    }
    messages << discarded;
    if (!messages.isEmpty()) {
        setError(messages.join("\n"));
    }
}

QString EnvironmentEditor::listName(const std::string& key) const {
    if (key.empty()) {
        return "Collection variables";
    }
    for (const core::Environment& env : session_->collection().environments) {
        if (env.slug == key) {
            return QString::fromStdString(env.name);
        }
    }
    return QString::fromStdString(key);
}

void EnvironmentEditor::select(const std::string& key) {
    const QString wanted = QString::fromStdString(key);
    for (int i = 0; i < list_->count(); ++i) {
        if (list_->item(i)->data(Qt::UserRole).toString() == wanted) {
            list_->setCurrentRow(i);
            return;
        }
    }
}

void EnvironmentEditor::onSelectionChanged() {
    if (refreshing_ || list_->currentItem() == nullptr) {
        return;
    }
    commitShown();
    shown_ = list_->currentItem()->data(Qt::UserRole).toString().toStdString();
    showDraft();
    updateButtons();
}

void EnvironmentEditor::onSessionChanged() {
    if (!applying_) {
        refresh();
    }
}

void EnvironmentEditor::updateButtons() {
    const bool isEnv = !shown_.empty();
    for (const char* name :
         {"renameEnvironmentButton", "duplicateEnvironmentButton", "deleteEnvironmentButton"}) {
        if (auto* b = findChild<QPushButton*>(name)) {
            b->setEnabled(isEnv);
        }
    }
}

void EnvironmentEditor::setError(const QString& text) { error_->setText(text); }

bool EnvironmentEditor::applyList(const std::string& key, const Draft& draft) {
    const std::optional<std::string> env =
        key.empty() ? std::nullopt : std::optional<std::string>(key);
    const auto have = [&]() -> const core::LocalValues* {
        const core::LocalState& local = session_->localState();
        if (key.empty()) {
            return &local.collection;
        }
        const auto it = local.environments.find(key);
        return it == local.environments.end() ? nullptr : &it->second;
    };
    for (const auto& [name, value] : draft.current) {
        const core::LocalValues* now = have();
        const auto found = now != nullptr ? now->find(name) : core::LocalValues::const_iterator{};
        if ((now == nullptr || found == now->end() || found->second != value) &&
            !session_->setCurrentValue(env, name, value)) {
            return false;
        }
    }
    // Values are set first and cleared last: a failure in between loses no value.
    if (draft.variables != draft.baseVariables) {
        const bool ok = key.empty() ? session_->updateCollectionVariables(draft.variables)
                                    : session_->updateEnvironmentVariables(key, draft.variables);
        if (!ok) {
            return false;
        }
    }
    for (const auto& entry : draft.baseCurrent) {
        const core::LocalValues* now = have();
        if (!draft.current.contains(entry.first) && now != nullptr && now->contains(entry.first) &&
            !session_->setCurrentValue(env, entry.first, std::nullopt)) {
            return false;
        }
    }
    return true;
}

bool EnvironmentEditor::apply() {
    if (session_.isNull()) {
        return false;
    }
    if (const QString p = table_->problem(); !p.isEmpty()) {
        setError(p);
        return false;
    }
    commitShown();
    for (const auto& [key, draft] : drafts_) {
        if (const QString dup = duplicateName(draft.variables); !dup.isEmpty()) {
            setError("The variable \"" + dup + "\" is listed twice");
            return false;
        }
        if (const QString bad = badName(draft); !bad.isEmpty()) {
            setError("Variable \"" + bad + "\": " +
                     QString::fromUtf8(core::kVariableNameRule.data(),
                                       static_cast<qsizetype>(core::kVariableNameRule.size())));
            return false;
        }
    }
    setError({});
    const std::map<std::string, Draft> work = drafts_;
    std::set<std::string> done;
    bool ok = true;
    applying_ = true;
    for (const auto& [key, draft] : work) {
        if (!applyList(key, draft)) {
            ok = false;
            break;
        }
        done.insert(key);
    }
    applying_ = false;
    // Written lists now equal the session; the others keep their edits, measured against what
    // the session holds now (so they are not mistaken for external changes).
    for (const std::string& key : keys()) {
        Draft fresh = sessionDraft(key);
        if (done.contains(key) || !drafts_.contains(key)) {
            drafts_[key] = std::move(fresh);
        } else {
            drafts_[key].baseVariables = std::move(fresh.baseVariables);
            drafts_[key].baseCurrent = std::move(fresh.baseCurrent);
        }
    }
    refresh();
    if (!ok) {
        setError("Could not save the variables (see the status bar of the main window)");
    }
    return ok;
}

void EnvironmentEditor::accept() {
    if (apply()) {
        QDialog::accept();
    }
}

bool EnvironmentEditor::addEnvironment(const QString& name) {
    if (session_.isNull()) {
        return false;
    }
    commitShown();
    const auto slug = session_->addEnvironment(name.toStdString());
    if (!slug) {
        setError("Could not add the environment");
        return false;
    }
    select(*slug);
    return true;
}

bool EnvironmentEditor::renameSelected(const QString& name) {
    if (session_.isNull() || shown_.empty()) {
        return false;
    }
    commitShown();
    const std::string oldSlug = shown_;
    const Draft kept = drafts_[oldSlug];
    ownChange_ = true;
    const bool renamed = session_->renameEnvironment(oldSlug, name.toStdString());
    ownChange_ = false;
    if (!renamed) {
        setError("Could not rename the environment");
        return false;
    }
    // The slug may have changed with the name: the draft follows.
    for (const core::Environment& env : session_->collection().environments) {
        if (env.name == name.toStdString()) {
            if (env.slug != oldSlug) {
                drafts_[env.slug] = kept;
            }
            shown_ = env.slug;
            showDraft();
            refresh();
            return true;
        }
    }
    return true;
}

bool EnvironmentEditor::duplicateSelected() {
    if (session_.isNull() || shown_.empty()) {
        return false;
    }
    commitShown();
    const auto slug = session_->duplicateEnvironment(std::string(shown_));
    if (!slug) {
        setError("Could not duplicate the environment");
        return false;
    }
    select(*slug);
    return true;
}

bool EnvironmentEditor::deleteSelected() {
    if (session_.isNull() || shown_.empty()) {
        return false;
    }
    commitShown();
    // A copy: the session's signal makes `shown_` change while it is still working.
    const std::string slug = shown_;
    ownChange_ = true;
    const bool removed = session_->removeEnvironment(slug);
    ownChange_ = false;
    if (!removed) {
        setError("Could not delete the environment");
        return false;
    }
    return true;
}

void EnvironmentEditor::askNew() {
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, "New Environment", "Name:", QLineEdit::Normal, {}, &ok)
            .trimmed();
    if (ok && !name.isEmpty()) {
        addEnvironment(name);
    }
}

void EnvironmentEditor::askRename() {
    if (list_->currentItem() == nullptr || shown_.empty()) {
        return;
    }
    bool ok = false;
    const QString name =
        QInputDialog::getText(this, "Rename Environment", "Name:", QLineEdit::Normal,
                              list_->currentItem()->text(), &ok)
            .trimmed();
    if (ok && !name.isEmpty()) {
        renameSelected(name);
    }
}

void EnvironmentEditor::askDelete() {
    if (list_->currentItem() == nullptr || shown_.empty()) {
        return;
    }
    const auto answer = QMessageBox::question(
        this, "Delete Environment",
        "Delete the environment \"" + list_->currentItem()->text() + "\" and its local values?");
    if (answer == QMessageBox::Yes) {
        deleteSelected();
    }
}

} // namespace mr::ui
