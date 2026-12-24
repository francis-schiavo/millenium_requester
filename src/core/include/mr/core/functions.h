#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace mr::core {

/// Longest function call text (the placeholder name, without braces) that is parsed, in bytes.
inline constexpr std::size_t kMaxFunctionCallBytes = 1024;

/// Most arguments a function call may have.
inline constexpr std::size_t kMaxFunctionArgs = 8;

/// Longest string argument of a function call, in bytes (after unescaping).
inline constexpr std::size_t kMaxFunctionStringArgBytes = 256;

/// Most characters (UTF-8 code points) of a function text or argument quoted in a message.
inline constexpr std::size_t kMaxShownFunctionChars = 60;

/// `text` as quoted in a function message: control characters become spaces and it is cut at
/// `kMaxShownFunctionChars` code points with `…`.
std::string shownFunctionText(std::string_view text);

/// True when the placeholder name is a function call: its first character is `A`–`Z`. Variable
/// names start with a lowercase letter, so the two never collide.
bool isFunctionName(std::string_view placeholderName);

/// One argument of a function call: a double-quoted string or a number (`[0-9]{1,9}`).
using FunctionArg = std::variant<std::string, std::int64_t>;

/// A parsed function call.
struct FunctionCall {
    /// The name with its namespaces, e.g. `"A.B"`.
    std::string name;
    /// The arguments in order; `Name` and `Name()` both have none.
    std::vector<FunctionArg> args;
};

/// Parses `Name ('.' Name)* ( '(' [arg (',' arg)*] ')' )?`, where each `Name` is
/// `[A-Z][A-Za-z0-9]*` and `arg` is a string in double quotes (escapes `\"` and `\\` only, no
/// control characters) or a number `[0-9]{1,9}`; spaces and tabs are allowed around the text,
/// the arguments and the commas, not between the name and `(`. Returns `nullopt` when malformed or
/// over the limits
/// (`kMaxFunctionCallBytes`, `kMaxFunctionArgs`, `kMaxFunctionStringArgBytes`).
std::optional<FunctionCall> parseFunctionCall(std::string_view text);

/// What a function call may depend on. One context serves every call of one send.
struct FunctionContext {
    /// Tree display names from the folder holding the request (`[0]`) up to the collection name
    /// (last); empty when the request is not in a collection.
    std::vector<std::string> folderNames;
    /// The instant every `Timestamp` of the send uses.
    std::chrono::system_clock::time_point now;
    /// Source of random 64-bit values; empty means a `std::random_device`-seeded `mt19937_64`
    /// (not cryptographically secure: `Uuidv4` is for request ids, not secrets).
    std::function<std::uint64_t()> random;
};

/// The outcome of a function call: a value, or `nullopt` with the reason in `error`.
struct FunctionResult {
    /// The value, when the call worked.
    std::optional<std::string> value;
    /// The reason the call failed (one short line), empty when it worked.
    std::string error;
};

/// Evaluates a parsed call in `context`.
FunctionResult evaluateFunction(const FunctionCall& call, const FunctionContext& context);

/// Parses and evaluates `text`; a malformed call fails with `Not a valid function call`.
FunctionResult callFunction(std::string_view text, const FunctionContext& context);

/// The reason `text` can never work (malformed, unknown function, wrong arguments, unknown
/// format), or empty when it may work. Errors that depend on the context (`ParentDir` without a
/// collection or above it) are not checked.
std::string checkFunctionCall(std::string_view text);

/// A function offered in suggestions.
struct FunctionInfo {
    /// The function name, e.g. `"Timestamp"`.
    std::string name;
    /// How it is written, e.g. `"Timestamp(\"format\")"`.
    std::string signature;
    /// One line saying what it gives.
    std::string description;
    /// True when the function takes arguments.
    bool takesArguments;
};

/// The functions in suggestion order: `Uuidv4`, `ParentDir`, `Timestamp`.
const std::vector<FunctionInfo>& functionList();

/// A function placeholder that could not be evaluated.
struct FunctionError {
    /// The placeholder name as typed (trimmed), without braces.
    std::string text;
    /// Why it failed.
    std::string reason;
};

} // namespace mr::core
