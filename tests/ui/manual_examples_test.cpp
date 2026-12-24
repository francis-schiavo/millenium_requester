// The scripting tutorial's code: every ```js block runs in the real engine, and the Insert example
// snippets it shows are the app's own, character for character.
#include "manual_library.h"
#include "mr/scripting/api.h"
#include "script_canned.h"
#include "script_examples.h"

#include <QString>
#include <QStringList>
#include <cstddef>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

namespace scripting = mr::scripting;
using mr::ui::detail::ManualLibrary;
using mr::ui::detail::ScriptExample;
using mr::ui::detail::scriptExamples;
using mr::ui::detail::ScriptKind;

/// One fenced ```js block of a chapter.
struct CodeBlock {
    QString code;    ///< The text between the fences, each line ending in `\n`.
    bool preRequest; ///< A `<!-- pre-request -->` line comes just above the fence.
    QString heading; ///< The `### ` heading above, when this is the first block under it.
    int line;        ///< 1-based line of the opening fence.
};

std::vector<CodeBlock> jsBlocks(const QString& markdown) {
    std::vector<CodeBlock> blocks;
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    QString heading;
    QString previous; // the last non-blank line before the current one
    for (qsizetype i = 0; i < lines.size(); ++i) {
        const QString& line = lines[i];
        if (line.startsWith(QStringLiteral("#"))) {
            heading = line.startsWith(QStringLiteral("### ")) ? line.mid(4).trimmed() : QString();
        }
        // Other fences (```text, ```yaml): skipped whole, so a `#` line in them is no heading.
        if (line.trimmed().startsWith(QStringLiteral("```")) &&
            line.trimmed() != QStringLiteral("```js")) {
            for (++i; i < lines.size() && lines[i].trimmed() != QStringLiteral("```"); ++i) {
            }
            previous = QStringLiteral("```");
            continue;
        }
        if (line.trimmed() == QStringLiteral("```js")) {
            CodeBlock block{.code = {},
                            .preRequest = previous == QStringLiteral("<!-- pre-request -->"),
                            .heading = heading,
                            .line = static_cast<int>(i + 1)};
            heading.clear(); // only the first block under a heading is the snippet
            for (++i; i < lines.size() && lines[i].trimmed() != QStringLiteral("```"); ++i) {
                block.code += lines[i] + QLatin1Char('\n');
            }
            blocks.push_back(block);
            previous = QStringLiteral("```");
            continue;
        }
        if (!line.trimmed().isEmpty()) {
            previous = line.trimmed();
        }
    }
    return blocks;
}

} // namespace

TEST(ManualExamples, TutorialCodeRuns) {
    const auto* page = ManualLibrary::instance().page(QStringLiteral("06-scripting-tutorial.md"));
    ASSERT_NE(page, nullptr);
    const std::vector<CodeBlock> blocks = jsBlocks(page->markdown);
    ASSERT_GE(blocks.size(), scriptExamples().size());

    // Every Insert example appears under a `### <title>` heading, exactly as the app inserts it.
    for (const ScriptExample& example : scriptExamples()) {
        SCOPED_TRACE(example.title.toStdString());
        const CodeBlock* shown = nullptr;
        for (const CodeBlock& block : blocks) {
            if (block.heading == example.title) {
                shown = &block;
            }
        }
        ASSERT_NE(shown, nullptr) << "no ### heading with this title above a ```js block";
        EXPECT_EQ(shown->code, example.code);
        EXPECT_EQ(shown->preRequest, example.kind == ScriptKind::PreRequest)
            << "line " << shown->line;
    }

    std::size_t preRequestBlocks = 0;
    for (const CodeBlock& block : blocks) {
        SCOPED_TRACE("06-scripting-tutorial.md line " + std::to_string(block.line));
        const std::string code = block.code.toStdString();
        if (block.preRequest) {
            ++preRequestBlocks;
            scripting::PreRequestInput in;
            in.request = mr_test::cannedRequest();
            in.scopes = mr_test::cannedScopes();
            in.stored = in.scopes;
            in.hasEnvironment = true;
            const scripting::PreRequestOutput out = scripting::runPreRequest(
                {{.origin = "Request pre-request", .fileName = "pre.js", .code = code}}, in, {},
                {});
            if (out.run.error) {
                FAIL() << out.run.error->message;
            }
            for (const scripting::TestResult& result : out.tests) {
                EXPECT_TRUE(result.passed) << result.name << ": " << result.message;
            }
        } else {
            scripting::TestsInput in;
            in.sentRequest = mr_test::cannedRequest();
            in.response = mr_test::cannedResponse();
            in.scopes = mr_test::cannedScopes();
            in.stored = in.scopes;
            in.hasEnvironment = true;
            const scripting::TestsOutput out = scripting::runTests(
                {{.origin = "Request tests", .fileName = "tests.js", .code = code}}, in, {}, {});
            EXPECT_TRUE(out.errors.empty()) << out.errors.front().message;
            for (const scripting::TestResult& result : out.results) {
                EXPECT_TRUE(result.passed) << result.name << ": " << result.message;
            }
        }
    }
    EXPECT_GE(preRequestBlocks, 3U);
    // The markers are HTML comments: the viewer does not show them (search covers rendered text).
    EXPECT_TRUE(ManualLibrary::instance().search(QStringLiteral("pre-request -->")).empty());
}
