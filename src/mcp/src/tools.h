/// @file
/// Internal: the state the MCP tools share and the functions that register them.
#pragma once

#include "mr/core/collection.h"
#include "mr/mcp/protocol.h"
#include "mr/ui/app_paths.h"

#include <QMetaObject>
#include <QString>
#include <QStringList>
#include <memory>
#include <nlohmann/json.hpp> // IWYU pragma: keep (json_fwd is ignored by the include check)
#include <stdexcept>
#include <string>

class QSettings;

namespace mr::ui {
class CollectionSession;
namespace detail {
class TokenBroker;
}
} // namespace mr::ui

namespace mr::mcp {

/// A refusal a tool reports as its one-line error (`Server` turns it into `isError`).
class ToolError : public std::runtime_error {
  public:
    using std::runtime_error::runtime_error;
};

/// What the tools of one `--mcp` process share: the collection directory, its session (null
/// until it opens) and the app settings.
class McpContext {
  public:
    /// Opens the collection in `dir` if there is one; `settings` (not owned) must outlive this.
    McpContext(QString dir, QSettings* settings);
    ~McpContext();
    McpContext(const McpContext&) = delete;
    McpContext& operator=(const McpContext&) = delete;

    /// The open session; throws `ToolError("No collection: <why>")` when there is none.
    ui::CollectionSession& session();
    /// The collection directory as given.
    [[nodiscard]] const QString& directory() const { return dir_; }
    /// The app settings (the send switch, script limits, the active environment).
    [[nodiscard]] QSettings& settings() const { return *settings_; }
    /// Tries to open the collection again (after `create_collection`); true on success.
    bool reopen();
    /// The app's config and data directories (globals, cookie jars).
    [[nodiscard]] const ui::AppPaths& paths() const { return paths_; }
    /// The OAuth 2.0 tokens of MCP sends: read from `tokens.local.yaml`, never written.
    std::shared_ptr<ui::detail::TokenBroker> tokens();

  private:
    QString dir_;
    QSettings* settings_;
    std::unique_ptr<ui::CollectionSession> session_;
    QString openError_;
    ui::AppPaths paths_ = ui::AppPaths::standard();
    std::shared_ptr<ui::detail::TokenBroker> tokens_;
};

/// The item path in `args[key]`: an array of slugs (`[]` is the root). Throws `ToolError`
/// otherwise.
core::ItemPath pathArg(const nlohmann::json& args, const char* key);

/// The non-empty string in `args[key]`; throws `ToolError` otherwise.
std::string stringArg(const nlohmann::json& args, const char* key);

/// A successful result: `structured`, with `notes` added when there are any.
ToolResult done(nlohmann::json structured, const nlohmann::json& notes);

/// Collects the session's `problem` messages while a tool writes, then saves once.
class Write {
  public:
    /// Starts collecting; throws `ToolError` when no collection is open.
    explicit Write(McpContext& context);
    ~Write();
    Write(const Write&) = delete;
    Write& operator=(const Write&) = delete;

    /// The session being written.
    ui::CollectionSession& session() { return session_; }

    /// Saves what is pending. Throws the first problem (or `fallback`) when `ok` is false or
    /// the save failed; else returns the problems as notes.
    nlohmann::json finish(bool ok, const std::string& fallback = "Could not save the collection");

  private:
    ui::CollectionSession& session_;
    QMetaObject::Connection connection_;
    QStringList problems_;
};

/// `a/b` for the path `{a, b}`.
std::string shownPath(const core::ItemPath& path);

/// Registers every tool on `server`; `context` must outlive it.
void addTools(Server& server, McpContext& context);

/// Registers the write tools for items and scripts (`create_*`, `update_*`, `rename_item`,
/// `move_item`, `delete_item`, `set_script`). Every write saves once through the session.
void addWriteTools(Server& server, McpContext& context);

/// Registers the variable, environment, New Resource and OpenAPI import tools.
void addVariableTools(Server& server, McpContext& context);

/// Registers `check_script`.
void addCheckTools(Server& server, McpContext& context);

/// Registers `send_request` and `run_folder` (refused unless Preferences › Let AI agents send
/// requests is on).
void addSendTools(Server& server, McpContext& context);

/// Registers the read tools (`get_collection`, `get_request`, `get_folder`, the help texts).
void addReadTools(Server& server, McpContext& context);

} // namespace mr::mcp
