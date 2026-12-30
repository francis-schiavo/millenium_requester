# mr_core

**Owns:** the data model (`model.h`: `Request`, `Response`, `Header`, `Body`, `Timings`),
`{{variable}}` resolution and the snake_case name rule (one optional `namespace:`) (`variables.h`: `isValidVariableName`), the
variable and environment model with scope building (`environment.h`: `Variable`, `Environment`,
`LocalState` with folder current values by `folderKey`, `Globals`, `buildScopes` with the folders
above a request (searched before the environment), and `describeVariable` / `listVariables` for tooltips and
completion) and order-preserving JSON pretty printing (`json_format.h`), and the functions of
`{{...}}` placeholders (`functions.h`: `Uuidv4`, `ParentDir(n)`, `Timestamp("format")`; a
placeholder whose name starts with `A`–`Z` is a call).

**Must not:** include or link Qt, touch the network or the file system. Allowed: the standard
library and nlohmann/json.

**Public entry points** (`include/mr/core/`, namespace `mr::core`): `resolveVariables`,
`resolveRequest`, `VariableScopes`, `isValidVariableName`, `guessResource` / `resourceRefusal` /
`makeResource` (resource.h: the five REST requests of New Resource), `listVariables`, `prettyPrintJson`,
`kMaxPrettyPrintBytes` (2 MB), `toCurl` (curl_export.h), `parseFunctionCall` / `evaluateFunction` /
`callFunction` / `checkFunctionCall` / `functionList` with `FunctionContext` (folder names, one
instant, a random source) and `FunctionError` (functions.h; `resolveVariables` with a context
evaluates them, without one leaves them as typed), `effectiveAuth` / `effectiveAuthSource` /
`effectiveOptions` / `applyAuth` (inherit.h), the OAuth 2.0 token record and its checks
(`OAuth2Token`, `isTokenValid`, `tokenMatches`, `ownerKey`: oauth2.h), URL query helpers (url.h),
`Cookie` and `cookieHeaderFor` (cookies.h), `HistoryEntry` (history.h), MD5/SHA digests, HMAC, hex
and the one Base64 (`digest`, `hmac`, `toHex`, `base64Encode`, `base64Decode`: digest.h; used by
scripting's `crypto`/`base64`, Basic auth and PKCE). `Response::truncated` marks a body cut at the
client's size cap.

**Test:** `ctest --preset dev -R 'Variables|Functions|Json'` or run `build/dev/tests/mr_core_tests`
(sources in `tests/core`).
