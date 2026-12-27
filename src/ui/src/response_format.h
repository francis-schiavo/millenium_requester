/// @file
/// Internal: pure helpers that turn a response into the texts the response view shows.
#pragma once

#include "mr/core/model.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <cstddef>
#include <string_view>

namespace mr::ui::detail {

/// Bytes shown in the hex view.
inline constexpr std::size_t kHexBytes = std::size_t{64} * 1024;

/// Most bytes of a body put into the text editor; a longer body is cut (the rest is not shown).
inline constexpr std::size_t kMaxDisplayBytes = std::size_t{8} * 1024 * 1024;

/// Texts longer than this many bytes get `wrapLongLines`, in Raw and in Pretty: Qt's text layout
/// of one long line costs about 0.3 s per MB on the UI thread.
inline constexpr std::size_t kWrapLongLinesBytes = std::size_t{256} * 1024;

/// Bodies up to this many bytes are pretty-printed on the UI thread; larger ones on a worker.
inline constexpr std::size_t kPrettyOnUiThreadBytes = kWrapLongLinesBytes;

/// Longest line `wrapLongLines` leaves, in characters.
inline constexpr qsizetype kMaxLineChars = 16 * 1024;

/// Largest image body decoded for the preview.
inline constexpr std::size_t kMaxImageBytes = std::size_t{64} * 1024 * 1024;

/// `text` with a newline inserted into every run of more than `kMaxLineChars` characters
/// without one. `continuationBlocks` (optional) receives the indices of the text blocks the
/// inserted newlines start, so `CodeEditor::markBreaksInserted` can undo them when copying. Only
/// the display uses it; the response body is unchanged.
QString wrapLongLines(const QString& text, QList<int>* continuationBlocks = nullptr);

/// "512 B", "1.2 KB" or "3.4 MB" (units of 1024).
QString formatSize(std::size_t bytes);

/// A duration in microseconds as milliseconds with one decimal: "12.3 ms".
QString formatMillis(long long microseconds);

/// Text shown for display: the decoded text, with long lines wrapped above
/// `kWrapLongLinesBytes` (see `wrapLongLines`).
struct DisplayText {
    /// The text to put into the editor.
    QString text;
    /// Blocks that start at a display-only newline (for `CodeEditor::markBreaksInserted`).
    QList<int> continuationBlocks;
    /// True when the bytes were not valid UTF-8 (the text then holds U+FFFD for them).
    bool invalidUtf8 = false;
};

/// `bytes` (UTF-8) as display text. An incomplete character at the end counts as invalid.
DisplayText displayText(std::string_view bytes);

/// The largest length up to `limit` at which `bytes` can be cut without splitting a UTF-8
/// character (moves back over at most three continuation bytes).
std::size_t cutAtCharacter(std::string_view bytes, std::size_t limit);

/// True when the first `kHexBytes` of `body` contain a NUL or are not valid UTF-8 (a multi-byte
/// character cut by that limit does not count).
bool looksBinary(const std::string& body);

/// The value of the response header `name` (case-insensitive); empty when absent.
QString headerValue(const core::Response& response, const char* name);

/// `offset  hex  ascii` lines for the first `kHexBytes` bytes of `body`, 16 bytes a line.
QString hexDump(const std::string& body);

/// The colour of the status label for `status`: 2xx `#008000`, 3xx `#000080`, 4xx and 5xx
/// `#c00000`, anything else black.
QString statusColour(int status);

} // namespace mr::ui::detail
