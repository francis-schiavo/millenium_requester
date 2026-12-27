#include "format_internal.h"
#include "mr/core/environment.h"

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace mr::storage::detail {

void emitVariables(std::string& out, const std::vector<core::Variable>& variables) {
    if (variables.empty()) {
        return;
    }
    out += "variables:\n";
    for (const auto& v : variables) {
        std::string entry;
        emitKey(entry, 4, "name", v.name);
        entry.erase(0, 4); // the "  - " prefix already occupies the key column
        if (!v.secret && !v.value.empty()) {
            emitKey(entry, 4, "value", v.value);
        }
        if (v.secret) {
            entry += "    secret: true\n";
        }
        out += "  - ";
        out += entry;
    }
}

std::vector<core::Variable> readVariables(const YAML::Node& map,
                                          std::vector<std::string>* ignoredSecrets) {
    std::vector<core::Variable> result;
    const YAML::Node list = readContainer(map, "variables", YAML::NodeType::Sequence);
    if (!list.IsDefined()) {
        return result;
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
        const YAML::Node n = list[i];
        const std::string where = "variables[" + std::to_string(i) + "]";
        if (!n.IsMap()) {
            throw FormatError(problem(where, "expected a map", n));
        }
        core::Variable v;
        v.name = readText(n, "name", "", where + ".");
        if (v.name.empty()) {
            throw FormatError(problem(where + ".name", "a variable needs a name", n));
        }
        v.value = readText(n, "value", "", where + ".");
        v.secret = readBool(n, "secret", where + ".").value_or(false);
        if (v.secret) {
            if (!v.value.empty() && ignoredSecrets != nullptr) {
                ignoredSecrets->push_back(v.name);
            }
            v.value.clear();
        }
        result.push_back(std::move(v));
    }
    return result;
}

void emitValues(std::string& out, const char* key, const core::LocalValues& values) {
    if (values.empty()) {
        return;
    }
    out += key;
    out += ":\n";
    for (const auto& [name, value] : values) {
        emitKeyText(out, 2, name, value);
    }
}

core::LocalValues readValues(const YAML::Node& map, const char* key) {
    core::LocalValues values;
    const YAML::Node n = readContainer(map, key, YAML::NodeType::Map);
    if (!n.IsDefined()) {
        return values;
    }
    for (const auto& entry : n) {
        const YAML::Node name = entry.first;
        const YAML::Node value = entry.second;
        if (!name.IsScalar()) {
            throw FormatError(problem(key, "names must be text", name));
        }
        if (!value.IsNull() && !value.IsScalar()) {
            throw FormatError(
                problem(std::string(key) + "." + name.Scalar(), "expected text", value));
        }
        values[name.Scalar()] = value.IsNull() ? std::string() : value.Scalar();
    }
    return values;
}

} // namespace mr::storage::detail
