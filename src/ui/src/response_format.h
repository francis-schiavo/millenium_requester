/// @file
/// Internal: pure helpers that turn a response into the texts the response view shows.
#pragma once

#include "mr/core/model.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <cstddef>

namespace mr::ui::detail {

/// Bytes shown in the hex view.
inline constexpr std::size_t kHexBytes = std::size_t{64} * 1024;

/// Most bytes of a body put into the text editor; a longer body is cut (the rest is not shown).
inline constexpr std::size_t kMaxDisplayBytes = std::size_t{8} * 1024 * 1024;

/// Texts longer than this many bytes get `wrapLongLines` (one 8 MB line makes Qt's text layout
/// block the UI thread for seconds).
inline constexpr std::size_t kWrapLongLinesBytes = std::size_t{2} * 1024 * 1024;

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
