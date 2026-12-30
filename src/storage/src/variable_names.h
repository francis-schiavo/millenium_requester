#pragma once

#include <mr/core/environment.h>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mr::storage::detail {

/// Collects the variable names that are not snake_case, each once per file, in the order they
/// are added, and builds the refusal text from them.
class BadNames {
  public:
    /// Adds the declared names of `variables` that break the rule, read from `file`.
    void addDeclared(const std::vector<core::Variable>& variables, const std::string& file);
    /// Adds the keys of `values` (current values) that break the rule, read from `file`.
    void addCurrent(const core::LocalValues& values, const std::string& file);
    /// True when no bad name was added.
    [[nodiscard]] bool empty() const { return names_.empty(); }
    /// "Variable names must be snake_case (lowercase letters, digits and _, starting with a
    /// letter; one namespace before a colon is allowed): <name> (<file>), ..."; empty when no bad
    /// name was added.
    [[nodiscard]] std::string error() const;

  private:
    void add(const std::string& name, const std::string& file);
    std::vector<std::pair<std::string, std::string>> names_;
    std::set<std::pair<std::string, std::string>> seen_;
};

/// True when every declared name of `variables` is snake_case.
bool allSnakeCase(const std::vector<core::Variable>& variables);

/// True when every key of `values` is snake_case.
bool allSnakeCase(const core::LocalValues& values);

} // namespace mr::storage::detail
