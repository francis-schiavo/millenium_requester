#include "params_tab.h"

#include "field_table.h"
#include "mr/core/url.h"

#include <vector>

namespace mr::ui {

FieldTable* makeParamsTable() {
    auto* table = new FieldTable({"Name", "Value"});
    table->setObjectName("paramsTable");
    return table;
}

std::vector<core::QueryParam> readParams(const FieldTable& table) {
    std::vector<core::QueryParam> params;
    for (const FieldTable::Row& row : table.rows()) {
        params.push_back(
            {row.cells.at(0).toStdString(), row.cells.at(1).toStdString(), row.enabled});
    }
    return params;
}

void showParams(FieldTable& table, const std::vector<core::QueryParam>& fromUrl) {
    std::vector<FieldTable::Row> rows;
    rows.reserve(fromUrl.size());
    for (const core::QueryParam& param : fromUrl) {
        rows.push_back(
            {.enabled = true,
             .cells = {QString::fromStdString(param.name), QString::fromStdString(param.value)},
             .isFile = false});
    }
    for (const FieldTable::Row& row : table.rows()) {
        if (!row.enabled) {
            rows.push_back(row);
        }
    }
    table.setRows(rows);
}

} // namespace mr::ui
