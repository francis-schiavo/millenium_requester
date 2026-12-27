#include "mr/ui/response_view.h"

#include "mr/core/json_format.h"
#include "mr/core/model.h"
#include "mr/scripting/api.h"
#include "mr/scripting/script.h"
#include "mr/ui/appearance.h"
#include "mr/ui/code_editor.h"
#include "response_format.h"
#include "test_results_view.h"

#include <QComboBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QStackedWidget>
#include <QString>
#include <QTabWidget>
#include <QTableWidget>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QtConcurrent>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <ratio>
#include <string_view>
#include <utility>
#include <vector>

namespace mr::ui {

namespace {

constexpr const char* kTruncatedNote = "Response truncated at 200 MB";
constexpr const char* kWrappedNote = "Long lines are wrapped for display";
constexpr const char* kInvalidUtf8Note = "Invalid UTF-8 shown as \xEF\xBF\xBD";

bool contentTypeIsJson(const QString& type) { return type.contains("json", Qt::CaseInsensitive); }

} // namespace

ResponseView::ResponseView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    tabs_ = new QTabWidget;
    tabs_->setObjectName("responseTabs");

    auto* corner = new QWidget;
    auto* cornerLayout = new QHBoxLayout(corner);
    cornerLayout->setContentsMargins(4, 0, 4, 0);
    const auto addLabel = [&](const char* name) {
        auto* label = new QLabel;
        label->setObjectName(name);
        cornerLayout->addWidget(label);
        return label;
    };
    tokenNoteLabel_ = addLabel("tokenNoteLabel");
    statusLabel_ = addLabel("statusLabel");
    statusLabel_->setTextFormat(Qt::RichText);
    timeLabel_ = addLabel("timeLabel");
    sizeLabel_ = addLabel("sizeLabel");
    versionLabel_ = addLabel("versionLabel");
    tabs_->setCornerWidget(corner, Qt::TopRightCorner);

    auto* body = new QWidget;
    auto* bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    auto* top = new QHBoxLayout;
    modeCombo_ = new QComboBox;
    modeCombo_->setObjectName("bodyModeCombo");
    forceButton_ = new QPushButton("Highlight anyway");
    forceButton_->setObjectName("forceHighlightButton");
    forceButton_->setToolTip("May take a few seconds for large bodies");
    forceButton_->hide();
    noteLabel_ = new QLabel;
    noteLabel_->setObjectName("noteLabel");
    top->addWidget(modeCombo_);
    top->addWidget(forceButton_);
    top->addWidget(noteLabel_, 1);
    bodyLayout->addLayout(top);
    stack_ = new QStackedWidget;
    editor_ = new CodeEditor;
    editor_->setObjectName("responseEditor");
    editor_->setReadOnly(true);
    stack_->addWidget(editor_);
    auto* scroll = new QScrollArea;
    scroll->setObjectName("imageScroll");
    imageLabel_ = new QLabel;
    imageLabel_->setObjectName("imageLabel");
    imageLabel_->setAlignment(Qt::AlignCenter);
    scroll->setWidget(imageLabel_);
    scroll->setWidgetResizable(true);
    stack_->addWidget(scroll);
    bodyLayout->addWidget(stack_, 1);
    tabs_->addTab(body, "Response");

    headersTable_ = new QTableWidget(0, 2);
    headersTable_->setObjectName("responseHeadersTable");
    headersTable_->setHorizontalHeaderLabels({"Name", "Value"});
    headersTable_->horizontalHeader()->setStretchLastSection(true);
    headersTable_->verticalHeader()->hide();
    headersTable_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tabs_->addTab(headersTable_, "Headers (0)");
    testsView_ = new TestResultsView;
    testsView_->setObjectName("testResultsView");
    tabs_->addTab(testsView_, "Test Results");
    consoleView_ = new ConsoleView;
    consoleView_->setObjectName("consoleView");
    tabs_->addTab(consoleView_, "Console");
    layout->addWidget(tabs_);

    connect(modeCombo_, &QComboBox::currentIndexChanged, this, &ResponseView::onModeChanged);
    connect(forceButton_, &QPushButton::clicked, this, &ResponseView::forceHighlight);
    connect(&imageWatcher_, &QFutureWatcher<QImage>::finished, this, &ResponseView::onImageDecoded);
    connect(&prettyWatcher_, &QFutureWatcher<PrettyText>::finished, this,
            &ResponseView::onPrettyDone);
}

ResponseView::~ResponseView() {
    // Detach so a late result calls nothing; the tasks own their data and end by themselves.
    imageWatcher_.disconnect(this);
    prettyWatcher_.disconnect(this);
}

void ResponseView::resetLabels() {
    tokenNoteLabel_->clear();
    statusLabel_->clear();
    timeLabel_->clear();
    timeLabel_->setToolTip({});
    sizeLabel_->clear();
    versionLabel_->clear();
    noteLabel_->clear();
    forceButton_->hide();
    tabs_->setTabText(1, "Headers (0)");
    headersTable_->setRowCount(0);
}

void ResponseView::clear() {
    showError({});
    showTests({});
    showConsole({});
}

void ResponseView::setHighlightConfirmation(std::function<bool(const QString&)> ask) {
    confirmHighlight_ = std::move(ask);
}

void ResponseView::showTokenNote(const QString& note) { tokenNoteLabel_->setText(note); }

void ResponseView::showTests(const std::vector<scripting::TestResult>& results) {
    testsView_->setResults(results);
    tabs_->setTabText(tabs_->indexOf(testsView_), TestResultsView::title(results));
}

void ResponseView::showConsole(const std::vector<scripting::ConsoleLine>& lines) {
    consoleView_->setLines(lines);
}

void ResponseView::showError(const QString& message) {
    imageWatcher_.setFuture({});
    prettyWatcher_.setFuture({});
    response_.reset();
    decoded_ = {};
    forced_ = false;
    resetLabels();
    modeCombo_->blockSignals(true);
    modeCombo_->clear();
    modeCombo_->blockSignals(false);
    stack_->setCurrentWidget(editor_);
    editor_->setLanguage("");
    editor_->setContent(message);
}

ResponseView::Mode ResponseView::currentMode() const {
    return static_cast<Mode>(modeCombo_->currentData().toInt());
}

bool ResponseView::prettyAvailable() const {
    const std::size_t size = response_->body.size();
    return json_ && !binary_ && size <= detail::kMaxDisplayBytes &&
           (size <= currentHighlightLimit() || forced_);
}

void ResponseView::buildModes() {
    modeCombo_->blockSignals(true);
    modeCombo_->clear();
    if (prettyAvailable()) {
        modeCombo_->addItem("Pretty", static_cast<int>(Mode::Pretty));
    }
    modeCombo_->addItem("Raw", static_cast<int>(Mode::Raw));
    modeCombo_->addItem("Hex", static_cast<int>(Mode::Hex));
    if (image_ && !imageFailed_) {
        modeCombo_->addItem("Image", static_cast<int>(Mode::Image));
    }
    Mode wanted = Mode::Raw;
    if (image_ && !imageFailed_) {
        wanted = Mode::Image;
    } else if (binary_ || (image_ && imageFailed_)) {
        wanted = Mode::Hex;
    } else if (prettyAvailable()) {
        wanted = Mode::Pretty;
    }
    modeCombo_->setCurrentIndex(modeCombo_->findData(static_cast<int>(wanted)));
    modeCombo_->blockSignals(false);
}

void ResponseView::fillHeaders(const std::vector<core::Header>& headers) {
    headersTable_->setRowCount(static_cast<int>(headers.size()));
    int row = 0;
    for (const core::Header& header : headers) {
        headersTable_->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(header.name)));
        headersTable_->setItem(row, 1, new QTableWidgetItem(QString::fromStdString(header.value)));
        ++row;
    }
    tabs_->setTabText(1, QString("Headers (%1)").arg(headers.size()));
}

void ResponseView::showResponse(const core::Response& response) {
    imageWatcher_.setFuture({});
    prettyWatcher_.setFuture({});
    response_ = std::make_shared<const core::Response>(response);
    decoded_ = {};
    forced_ = false;
    imageFailed_ = false;
    binary_ = detail::looksBinary(response.body);
    const QString type = detail::headerValue(response, "content-type");
    json_ = contentTypeIsJson(type);
    image_ = type.startsWith("image/", Qt::CaseInsensitive);

    const QString colour = detail::statusColour(response.status);
    statusLabel_->setText(QString("<b style=\"color:%1\">%2 %3</b>")
                              .arg(colour)
                              .arg(response.status)
                              .arg(QString::fromStdString(response.reason).toHtmlEscaped()));
    const auto& t = response.timings;
    const auto totalMs = std::chrono::duration<double, std::milli>(t.total).count();
    timeLabel_->setText(totalMs < 10.0 ? QString::number(totalMs, 'f', 1) + " ms"
                                       : QString::number(static_cast<long long>(totalMs)) + " ms");
    timeLabel_->setToolTip(
        QString("DNS: %1\nConnect: %2\nTLS: %3\nFirst byte: %4\nTotal: %5")
            .arg(detail::formatMillis(t.dns.count()), detail::formatMillis(t.connect.count()),
                 detail::formatMillis(t.tls.count()), detail::formatMillis(t.firstByte.count()),
                 detail::formatMillis(t.total.count())));
    sizeLabel_->setText(detail::formatSize(response.body.size()));
    versionLabel_->setText(QString::fromStdString(response.httpVersion));
    fillHeaders(response.headers);

    if (image_ && response.body.size() <= detail::kMaxImageBytes) {
        const auto body = response_;
        imageWatcher_.setFuture(QtConcurrent::run([body] {
            QImage image;
            image.loadFromData(reinterpret_cast<const uchar*>(body->body.data()),
                               static_cast<int>(body->body.size()));
            return image;
        }));
    } else if (image_) {
        imageFailed_ = true;
    }
    shownLimit_ = currentHighlightLimit();
    buildModes();
    render();
    if (response.truncated) {
        emit statusMessage(kTruncatedNote);
    }
}

void ResponseView::refreshLimit() {
    if (!response_ || shownLimit_ == currentHighlightLimit()) {
        return;
    }
    shownLimit_ = currentHighlightLimit();
    prettyWatcher_.setFuture({});
    buildModes();
    render();
}

void ResponseView::showModeNote(const QStringList& notes) {
    QStringList all;
    if (response_->truncated) {
        all << kTruncatedNote;
    }
    if (imageFailed_) {
        all << "Cannot display image";
    }
    all << notes;
    noteLabel_->setText(all.join(". "));
}

void ResponseView::render() {
    if (!response_ || modeCombo_->currentIndex() < 0) {
        return;
    }
    const core::Response& response = *response_;
    const std::size_t size = response.body.size();
    const Mode mode = currentMode();
    QStringList notes;
    forceButton_->setVisible(json_ && !binary_ && !forced_ && size > currentHighlightLimit() &&
                             mode == Mode::Raw);
    stack_->setCurrentWidget(editor_);
    switch (mode) {
    case Mode::Image:
        renderImage();
        return;
    case Mode::Hex:
        editor_->setLanguage("");
        editor_->setContent(detail::hexDump(response.body));
        if (size > detail::kHexBytes) {
            notes << QString("Showing the first 64 KiB of %1").arg(detail::formatSize(size));
        }
        break;
    case Mode::Pretty: {
        // Fixed threshold: the user limit never decides which thread formats.
        // The document is built where the text is formatted: building the blocks of a pretty
        // text costs about 0.2 s per 100,000 lines.
        QThread* uiThread = thread();
        const auto format = [uiThread](const core::Response& body) {
            PrettyText out;
            const auto pretty = core::prettyPrintJson(body.body, detail::kMaxDisplayBytes);
            if (pretty) {
                detail::DisplayText shown = detail::displayText(*pretty);
                out.formatted = true;
                out.document =
                    std::make_shared<PreparedDocument>(shown.text, pretty->size(), uiThread);
                out.continuationBlocks = std::move(shown.continuationBlocks);
            }
            return out;
        };
        if (size <= detail::kPrettyOnUiThreadBytes) {
            editor_->setLanguage("JSON");
            showPretty(format(response));
            return;
        }
        editor_->setContent("Formatting…");
        editor_->setLanguage("JSON");
        const auto body = response_;
        prettyWatcher_.setFuture(QtConcurrent::run([body, format] { return format(*body); }));
        break;
    }
    case Mode::Raw: {
        editor_->setLanguage(json_ && !binary_ ? "JSON" : "");
        showRawBody(notes);
        break;
    }
    }
    showModeNote(notes);
}

void ResponseView::renderImage() {
    stack_->setCurrentIndex(1);
    if (decoded_.isNull()) {
        imageLabel_->setPixmap({});
        imageLabel_->setText("Decoding image…");
        showModeNote({});
        return;
    }
    imageLabel_->setPixmap(QPixmap::fromImage(decoded_));
    showModeNote({QString("%1 × %2 pixels").arg(decoded_.width()).arg(decoded_.height())});
}

void ResponseView::onModeChanged() { render(); }

void ResponseView::forceHighlight() {
    if (!response_) {
        return;
    }
    // The highlighter works on the editor's document, so it runs on the UI thread: ask first.
    const auto shown = response_;
    const QString question =
        QString("Highlighting %1 may pause the app for a few seconds. Highlight anyway?")
            .arg(detail::formatSize(shown->body.size()));
    const QPointer<ResponseView> self(this);
    const bool yes = confirmHighlight_ ? confirmHighlight_(question)
                                       : QMessageBox::question(this, "Highlight anyway",
                                                               question) == QMessageBox::Yes;
    if (self.isNull()) {
        return; // the view went away while the question was open
    }
    if (!yes || response_ != shown) {
        return; // declined, or replaced while the question was open
    }
    forceButton_->setEnabled(false);
    noteLabel_->setText("Highlighting…");
    // Let the label paint before the editor spends its seconds highlighting.
    QTimer::singleShot(0, this, [this, shown] {
        forceButton_->setEnabled(true);
        if (!response_ || response_ != shown) {
            return; // cleared or replaced meanwhile
        }
        forced_ = true;
        buildModes();
        render();
    });
}

void ResponseView::onImageDecoded() {
    if (!response_ || imageWatcher_.future().resultCount() == 0) {
        return; // the watcher was only reset
    }
    decoded_ = imageWatcher_.result();
    if (decoded_.isNull()) {
        imageFailed_ = true;
        buildModes(); // drops the Image entry and falls back to Hex (or Raw)
    }
    render();
}

void ResponseView::onPrettyDone() {
    if (!response_ || currentMode() != Mode::Pretty || prettyWatcher_.future().resultCount() == 0) {
        return;
    }
    showPretty(prettyWatcher_.result());
}

void ResponseView::showPretty(const PrettyText& pretty) {
    QStringList notes;
    if (pretty.formatted) {
        editor_->setPreparedContent(*pretty.document, forced_);
        if (!pretty.continuationBlocks.isEmpty()) {
            editor_->markBreaksInserted(pretty.continuationBlocks);
            notes << kWrappedNote;
        }
    } else {
        // Not formattable (too large or invalid): the start of the raw body, as Raw mode shows.
        showRawBody(notes);
    }
    showModeNote(notes);
}

void ResponseView::showRawBody(QStringList& notes) {
    const std::string& body = response_->body;
    const std::size_t size = body.size();
    // The cut never splits a character: that would show as U+FFFD at the end.
    const std::size_t shown = detail::cutAtCharacter(body, detail::kMaxDisplayBytes);
    // Qt's text layout needs about 0.3 s per MB of one unbroken line, highlighted or not (measured:
    // 1 MB 0.3 s, 4 MB 1.2 s), so above `kWrapLongLinesBytes` long lines are broken for display
    // whatever the highlight limit (copying a selection gives the original text again).
    const detail::DisplayText text = detail::displayText(std::string_view(body).substr(0, shown));
    const bool plain = !forced_ && shown > currentHighlightLimit();
    // The display-only breaks do not count toward the highlight limit.
    editor_->setContent(text.text, shown, forced_);
    if (!text.continuationBlocks.isEmpty()) {
        editor_->markBreaksInserted(text.continuationBlocks);
        notes << kWrappedNote;
    }
    if (text.invalidUtf8) {
        notes << kInvalidUtf8Note;
    }
    if (shown < size) {
        notes << QString("Showing the first 8 MiB of %1").arg(detail::formatSize(size));
    } else if (plain && json_ && !binary_) {
        notes << "Large body: shown without highlighting";
    }
}

} // namespace mr::ui
