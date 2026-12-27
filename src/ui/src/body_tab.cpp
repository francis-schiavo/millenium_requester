#include "body_tab.h"

#include "field_table.h"
#include "mr/core/model.h"
#include "mr/ui/code_editor.h"
#include "variable_completer.h"
#include "variable_highlight.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QStackedWidget>
#include <QString>
#include <QVBoxLayout>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

enum Page : std::uint8_t { kNonePage, kEditorPage, kFormPage, kMultipartPage, kFilePage };

struct KindButton {
    core::BodyKind kind;
    const char* label;
    const char* objectName;
};

constexpr std::array<KindButton, 6> kKindButtons = {{
    {.kind = core::BodyKind::None, .label = "None", .objectName = "bodyKindNone"},
    {.kind = core::BodyKind::Json, .label = "JSON", .objectName = "bodyKindJson"},
    {.kind = core::BodyKind::Form, .label = "Form", .objectName = "bodyKindForm"},
    {.kind = core::BodyKind::Multipart, .label = "Multipart", .objectName = "bodyKindMultipart"},
    {.kind = core::BodyKind::Raw, .label = "Raw", .objectName = "bodyKindRaw"},
    {.kind = core::BodyKind::File, .label = "File", .objectName = "bodyKindFile"},
}};

QComboBox* makeContentTypeCombo(const QString& objectName, const QStringList& presets) {
    auto* combo = new QComboBox;
    combo->setObjectName(objectName);
    combo->setEditable(true);
    combo->addItems(presets);
    combo->setCurrentIndex(-1);
    combo->lineEdit()->setPlaceholderText(presets.first());
    return combo;
}

std::vector<FieldTable::Row> toRows(const std::vector<core::FormField>& fields) {
    std::vector<FieldTable::Row> rows;
    rows.reserve(fields.size());
    for (const core::FormField& field : fields) {
        rows.push_back(
            {.enabled = field.enabled,
             .cells = {QString::fromStdString(field.name), QString::fromStdString(field.value),
                       QString::fromStdString(field.contentType)},
             .isFile = field.isFile});
    }
    return rows;
}

std::vector<core::FormField> toFields(const FieldTable& table, bool multipart) {
    std::vector<core::FormField> fields;
    for (const FieldTable::Row& row : table.rows()) {
        if (row.cells.at(0).trimmed().isEmpty()) {
            continue;
        }
        core::FormField field;
        field.name = row.cells.at(0).trimmed().toStdString();
        field.value = row.cells.at(1).toStdString();
        field.enabled = row.enabled;
        if (multipart) {
            field.isFile = row.isFile;
            if (field.isFile) {
                std::ranges::replace(field.value, '\\', '/');
            }
            field.contentType = row.cells.at(2).trimmed().toStdString();
        }
        fields.push_back(field);
    }
    return fields;
}

/// The line end most of the line ends of `text` use: `\r\n`, `\n` or a lone `\r`; `\n` when
/// there is none, or on a tie.
std::string dominantLineEnd(std::string_view text) {
    std::size_t crlf = 0;
    std::size_t lf = 0;
    std::size_t cr = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') {
                ++crlf;
                ++i;
            } else {
                ++cr;
            }
        } else if (text[i] == '\n') {
            ++lf;
        }
    }
    if (crlf > lf && crlf >= cr) {
        return "\r\n";
    }
    if (cr > lf && cr > crlf) {
        return "\r";
    }
    return "\n";
}

} // namespace

QString storedFilePath(const QString& absolute, const QString& collectionDir) {
    if (!collectionDir.isEmpty()) {
        const QString relative = QDir(collectionDir).relativeFilePath(absolute);
        if (!relative.isEmpty() && !QDir::isAbsolutePath(relative) && relative != ".." &&
            !relative.startsWith("../")) {
            return QDir::fromNativeSeparators(relative);
        }
    }
    return QDir::fromNativeSeparators(absolute);
}

BodyTab::BodyTab(std::function<QString()> collectionDir, QWidget* parent)
    : QWidget(parent), collectionDir_(std::move(collectionDir)), kinds_(new QButtonGroup(this)),
      pages_(new QStackedWidget), editor_(new CodeEditor), rawRow_(new QWidget),
      rawContentType_(
          makeContentTypeCombo("rawContentType", {"text/plain", "application/xml", "text/html",
                                                  "application/javascript", "text/csv"})),
      formTable_(new FieldTable({"Name", "Value"})),
      multipartTable_(new FieldTable({"Name", "Value / file", "Content type"}, true)),
      filePath_(new QLineEdit),
      fileContentType_(makeContentTypeCombo(
          "bodyFileContentType",
          {"application/octet-stream", "application/json", "text/plain", "application/pdf"})) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* row = new QHBoxLayout;
    for (const KindButton& spec : kKindButtons) {
        auto* button = new QRadioButton(spec.label);
        button->setObjectName(spec.objectName);
        kinds_->addButton(button, static_cast<int>(spec.kind));
        row->addWidget(button);
    }
    kinds_->button(static_cast<int>(core::BodyKind::None))->setChecked(true);
    row->addStretch(1);
    layout->addLayout(row);
    layout->addWidget(pages_, 1);

    pages_->addWidget(new QLabel("This request has no body."));

    auto* editorPage = new QWidget;
    auto* editorLayout = new QVBoxLayout(editorPage);
    editorLayout->setContentsMargins(0, 0, 0, 0);
    auto* rawLayout = new QHBoxLayout(rawRow_);
    rawLayout->setContentsMargins(0, 0, 0, 0);
    rawLayout->addWidget(new QLabel("Content type:"));
    rawLayout->addWidget(rawContentType_, 1);
    editor_->setObjectName("bodyEditor");
    editorLayout->addWidget(rawRow_);
    editorLayout->addWidget(editor_, 1);
    pages_->addWidget(editorPage);

    formTable_->setObjectName("formTable");
    pages_->addWidget(formTable_);
    multipartTable_->setObjectName("multipartTable");
    pages_->addWidget(multipartTable_);

    auto* filePage = new QWidget;
    auto* fileLayout = new QVBoxLayout(filePage);
    auto* fileRow = new QHBoxLayout;
    filePath_->setObjectName("bodyFilePath");
    filePath_->setPlaceholderText("File sent as the body");
    auto* browse = new QPushButton("Browse…");
    browse->setObjectName("bodyFileBrowse");
    fileRow->addWidget(filePath_, 1);
    fileRow->addWidget(browse);
    auto* typeRow = new QHBoxLayout;
    typeRow->addWidget(new QLabel("Content type:"));
    typeRow->addWidget(fileContentType_, 1);
    fileLayout->addLayout(fileRow);
    fileLayout->addLayout(typeRow);
    fileLayout->addStretch(1);
    pages_->addWidget(filePage);

    connect(kinds_, &QButtonGroup::idToggled, this, [this](int, bool on) {
        if (on) {
            onKindToggled();
        }
    });
    connect(editor_, &QPlainTextEdit::textChanged, this, [this] { onBodyTextChanged(); });
    formTable_->setWarnNamelessRows(true);
    multipartTable_->setWarnNamelessRows(true);
    connect(formTable_, &FieldTable::nameHint, this, &BodyTab::hint);
    connect(multipartTable_, &FieldTable::nameHint, this, &BodyTab::hint);
    connect(formTable_, &FieldTable::changed, this, &BodyTab::changed);
    connect(multipartTable_, &FieldTable::changed, this, &BodyTab::changed);
    connect(multipartTable_, &FieldTable::fileBrowseRequested, this, &BodyTab::browseMultipartFile);
    connect(filePath_, &QLineEdit::textEdited, this, &BodyTab::changed);
    connect(browse, &QPushButton::clicked, this, &BodyTab::browseBodyFile);
    connect(rawContentType_, &QComboBox::currentTextChanged, this, &BodyTab::changed);
    connect(fileContentType_, &QComboBox::currentTextChanged, this, &BodyTab::changed);
    showKind();
}

core::BodyKind BodyTab::kind() const { return static_cast<core::BodyKind>(kinds_->checkedId()); }

void BodyTab::showKind() {
    const core::BodyKind current = kind();
    const bool json = current == core::BodyKind::Json;
    // Only the highlighting changes: resetting the text would empty the undo history.
    editor_->setLanguage(json ? "JSON" : "");
    rawRow_->setVisible(current == core::BodyKind::Raw);
    switch (current) {
    case core::BodyKind::None:
        pages_->setCurrentIndex(kNonePage);
        break;
    case core::BodyKind::Json:
    case core::BodyKind::Raw:
        pages_->setCurrentIndex(kEditorPage);
        break;
    case core::BodyKind::Form:
        pages_->setCurrentIndex(kFormPage);
        break;
    case core::BodyKind::Multipart:
        pages_->setCurrentIndex(kMultipartPage);
        break;
    case core::BodyKind::File:
        pages_->setCurrentIndex(kFilePage);
        break;
    }
}

void BodyTab::onKindToggled() {
    showKind();
    emit changed();
}

void BodyTab::onBodyTextChanged() {
    // Re-highlighting also fires textChanged (format-only); only a text change is an edit.
    const QString text = editor_->toPlainText();
    if (text != lastText_) {
        lastText_ = text;
        emit changed();
    }
}

void BodyTab::setVariableSupport(VariableLookup lookup, VariableLister lister) {
    delete variables_;
    variables_ = new BodyVariableHighlighter(editor_, lookup);
    delete completer_;
    completer_ = new VariableCompleter(editor_, lister);
    attachVariableSupport(filePath_, lookup, lister);
    formTable_->setVariableSupport(lookup, lister);
    // Multipart: name and value / file path; the content type is not resolved.
    multipartTable_->setVariableSupport(std::move(lookup), std::move(lister), 2);
}

void BodyTab::refreshVariables() {
    if (variables_ != nullptr) {
        variables_->refresh();
    }
    if (auto* path =
            filePath_->findChild<UrlVariableHighlighter*>(QString(), Qt::FindDirectChildrenOnly)) {
        path->refresh();
    }
    formTable_->refreshVariables();
    multipartTable_->refreshVariables();
}

void BodyTab::setBody(const core::Body& body) {
    stored_ = body;
    kinds_->button(static_cast<int>(body.kind))->setChecked(true);
    showKind();
    editor_->setContent(QString::fromStdString(body.text));
    lastText_ = editor_->toPlainText();
    // The editor turns every line end into `\n`: keep the text as loaded for an untouched body.
    loadedText_ = body.text;
    loadedShown_ = lastText_;
    lineEnd_ = dominantLineEnd(body.text);
    rawContentType_->setCurrentText(QString::fromStdString(body.contentType));
    fileContentType_->setCurrentText(QString::fromStdString(body.contentType));
    formTable_->setRows(body.kind == core::BodyKind::Form ? toRows(body.fields)
                                                          : std::vector<FieldTable::Row>{});
    multipartTable_->setRows(body.kind == core::BodyKind::Multipart
                                 ? toRows(body.fields)
                                 : std::vector<FieldTable::Row>{});
    filePath_->setText(QString::fromUtf8(body.filePath));
}

std::string BodyTab::editorText() const {
    const QString shown = editor_->toPlainText();
    if (shown == loadedShown_) {
        return loadedText_;
    }
    std::string text = shown.toStdString();
    if (lineEnd_ == "\n") {
        return text;
    }
    std::string out;
    out.reserve(text.size() + static_cast<std::size_t>(std::ranges::count(text, '\n')));
    for (const char c : text) {
        if (c == '\n') {
            out += lineEnd_;
        } else {
            out += c;
        }
    }
    return out;
}

core::Body BodyTab::body() const {
    core::Body result;
    result.kind = kind();
    // Only the kinds that show a content type keep one (Raw and File read theirs below); a Json
    // body keeps the type it was stored with. Anything left over from another kind is dropped.
    if (result.kind == core::BodyKind::Json && stored_.kind == core::BodyKind::Json) {
        result.contentType = stored_.contentType;
    }
    switch (result.kind) {
    case core::BodyKind::None:
        break;
    case core::BodyKind::Json:
        result.text = editorText();
        break;
    case core::BodyKind::Raw:
        result.text = editorText();
        result.contentType = rawContentType_->currentText().trimmed().toStdString();
        break;
    case core::BodyKind::Form:
        result.fields = toFields(*formTable_, false);
        break;
    case core::BodyKind::Multipart:
        result.fields = toFields(*multipartTable_, true);
        break;
    case core::BodyKind::File:
        result.filePath = filePath_->text().toUtf8().toStdString();
        std::ranges::replace(result.filePath, '\\', '/'); // stored paths always use '/'
        result.contentType = fileContentType_->currentText().trimmed().toStdString();
        break;
    }
    return result;
}

void BodyTab::chooseBodyFile(const QString& absolutePath) {
    filePath_->setText(storedFilePath(absolutePath, collectionDir_ ? collectionDir_() : QString()));
    emit changed();
}

void BodyTab::chooseMultipartFile(int row, const QString& absolutePath) {
    multipartTable_->setCellText(
        row, 1, storedFilePath(absolutePath, collectionDir_ ? collectionDir_() : QString()));
    if (QPushButton* button = multipartTable_->fileButton(row); button != nullptr) {
        button->setChecked(true);
    }
}

void BodyTab::browseBodyFile() {
    const QString dir = collectionDir_ ? collectionDir_() : QString();
    const QString path = QFileDialog::getOpenFileName(this, "Choose body file", dir);
    if (!path.isEmpty()) {
        chooseBodyFile(path);
    }
}

void BodyTab::browseMultipartFile(int row) {
    const QString dir = collectionDir_ ? collectionDir_() : QString();
    finishMultipartBrowse(row, QFileDialog::getOpenFileName(this, "Choose file part", dir));
}

void BodyTab::finishMultipartBrowse(int row, const QString& absolutePath) {
    if (!absolutePath.isEmpty()) {
        chooseMultipartFile(row, absolutePath);
    } else if (QPushButton* button = multipartTable_->fileButton(row); button != nullptr) {
        button->setChecked(false); // cancelled: the row stays a text part
    }
}

} // namespace mr::ui
