# mr_core

**Owns:** the data model (`model.h`: `Request`, `Response`, `Header`, `Body`, `Timings`),
`{{variable}}` resolution (`variables.h`) and order-preserving JSON pretty printing
(`json_format.h`).

**Must not:** include or link Qt, touch the network or the file system. Allowed: the standard
library and nlohmann/json.

**Public entry points** (`include/mr/core/`, namespace `mr::core`): `resolveVariables`,
`resolveRequest`, `VariableScopes`, `prettyPrintJson`, `kMaxPrettyPrintBytes` (2 MB).

**Test:** `ctest --preset dev -R 'Variables|Json'` or run `build/dev/tests/mr_core_tests`
(sources in `tests/core`).
