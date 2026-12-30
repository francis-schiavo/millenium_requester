/// @file
/// Internal: reading an OpenAPI spec and importing it into an open collection, without widgets
/// (shared by the import wizard and the MCP server's `import_openapi`).
#pragma once

#include "mr/core/collection.h"
#include "mr/openapi/import.h"
#include "mr/openapi/spec.h"

#include <QString>
#include <QStringList>
#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace mr::ui {

class CollectionSession;

namespace detail {

/// What reading a spec on the worker thread gives.
struct ReadOutcome {
    std::string error;
    std::optional<openapi::ImportResult> result;
    std::string version;
    std::vector<openapi::Problem> warnings;
};

/// Reads and imports @p file (no URL is fetched; `$ref`s stay inside its folder); stops early
/// once @p cancel is set (the result is then dropped).
ReadOutcome readSpec(const std::filesystem::path& file, const std::atomic<bool>& cancel);

/// The notes the wizard shows before importing @p result into @p session's collection
/// (`Kept the collection's value for: ...`, `The environment's value is used for: ...`,
/// `Renamed auth variables the collection already uses: ...`, the servers note).
QStringList intoOpenNotes(const CollectionSession& session, const openapi::ImportResult& result);

/// What `importIntoOpen` did: the new folder's path, or nullopt with `error`.
struct IntoOpenOutcome {
    std::optional<core::ItemPath> path;
    QStringList notes;
    QString error;
};

/// Adds @p result's collection as one folder below @p parent of @p session's collection, saved
/// once (`CollectionSession::importFolder`): the spec's auth on that folder, auth variables the
/// collection already uses renamed, no scripts. `error` is
/// `Could not import into "<name>": <why>`.
IntoOpenOutcome importIntoOpen(CollectionSession& session, const openapi::ImportResult& result,
                               const core::ItemPath& parent);

} // namespace detail

} // namespace mr::ui
