#pragma once

#include "field_table.h"
#include "mr/core/url.h"

#include <vector>

namespace mr::ui {

/// Builds the Params table (`paramsTable`): enable checkbox + name, value.
FieldTable* makeParamsTable();

/// The parameters in the table, enabled or not (rows with a name or a value).
std::vector<core::QueryParam> readParams(const FieldTable& table);

/// Shows `fromUrl` (the enabled parameters of the URL) in the table and keeps the rows the user
/// disabled, after them. Does not emit `changed`; the URL is never touched.
void showParams(FieldTable& table, const std::vector<core::QueryParam>& fromUrl);

} // namespace mr::ui
