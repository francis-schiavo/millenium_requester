#include "variable_names.h"

#include "mr/core/environment.h"

#include <algorithm>
#include <cstddef>
#include <mr/core/variables.h>
#include <string>
#include <utility>
#include <vector>

namespace mr::storage::detail {

void BadNames::add(const std::string& name, const std::string& file) {
    if (core::isValidVariableName(name)) {
        return;
    }
    std::pair<std::string, std::string> entry{name, file};
    if (seen_.insert(entry).second) {
        names_.push_back(std::move(entry));
    }
}

void BadNames::addDeclared(const std::vector<core::Variable>& variables, const std::string& file) {
    for (const auto& variable : variables) {
        add(variable.name, file);
    }
}

void BadNames::addCurrent(const core::LocalValues& values, const std::string& file) {
    for (const auto& entry : values) {
        add(entry.first, file);
    }
}

std::string BadNames::error() const {
    if (names_.empty()) {
        return {};
    }
    std::string text = "Variable names must be snake_case (lowercase letters, digits and _, "
                       "starting with a letter; one namespace before a colon is allowed): ";
    for (std::size_t i = 0; i < names_.size(); ++i) {
        if (i > 0) {
            text += ", ";
        }
        text += names_[i].first + " (" + names_[i].second + ")";
    }
    return text;
}

bool allSnakeCase(const std::vector<core::Variable>& variables) {
    return std::ranges::all_of(
        variables, [](const core::Variable& v) { return core::isValidVariableName(v.name); });
}

bool allSnakeCase(const core::LocalValues& values) {
    return std::ranges::all_of(
        values, [](const auto& entry) { return core::isValidVariableName(entry.first); });
}

} // namespace mr::storage::detail
