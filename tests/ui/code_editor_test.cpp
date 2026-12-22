#include <QTextDocument>
#include <gtest/gtest.h>
#include <mr/core/json_format.h>
#include <mr/ui/code_editor.h>

using mr::ui::CodeEditor;

namespace {
constexpr int kThreeMiB = 3 * 1024 * 1024;
} // namespace

TEST(CodeEditor, HighlightsSmallJson) {
    CodeEditor e;
    e.setLanguage("JSON");
    e.setContent(R"({"a":1})");
    EXPECT_TRUE(e.isHighlighting());
}

TEST(CodeEditor, DoesNotHighlightUnknownLanguage) {
    CodeEditor e;
    e.setLanguage("No Such Language");
    e.setContent("abc");
    EXPECT_FALSE(e.isHighlighting());
}

TEST(CodeEditor, DisablesHighlightingAboveLimit) {
    CodeEditor e;
    e.setLanguage("JSON");
    const int size = kThreeMiB;
    e.setContent(QString(size, 'a'));
    EXPECT_FALSE(e.isHighlighting());
    EXPECT_EQ(e.document()->characterCount() - 1, size);
}

TEST(CodeEditor, LimitIsMeasuredInUtf8BytesAndIsExclusive) {
    CodeEditor e;
    e.setLanguage("JSON");
    const auto limit = static_cast<int>(mr::core::kMaxPrettyPrintBytes);
    e.setContent(QString(limit, 'a'));
    EXPECT_TRUE(e.isHighlighting());
    // 'é' is 2 bytes in UTF-8: half as many characters, but just over the limit.
    e.setContent(QString(limit / 2 + 1, QChar(0xE9)));
    EXPECT_FALSE(e.isHighlighting());
}

TEST(CodeEditor, ReenablesHighlightingForSmallContent) {
    CodeEditor e;
    e.setLanguage("JSON");
    e.setContent(QString(kThreeMiB, 'a'));
    ASSERT_FALSE(e.isHighlighting());
    e.setContent("{}");
    EXPECT_TRUE(e.isHighlighting());
}

TEST(CodeEditor, GutterWidthFollowsLineCountAfterShow) {
    CodeEditor e;
    e.resize(400, 300);
    e.show();
    e.setContent("1\n2");
    const int narrow = e.gutterWidth();
    e.setContent(QString("x\n").repeated(99) + "x");
    EXPECT_GT(e.lineNumberAreaWidth(), narrow);
    EXPECT_EQ(e.gutterWidth(), e.lineNumberAreaWidth());
}
