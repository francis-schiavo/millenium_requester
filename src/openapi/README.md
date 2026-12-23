# mr_openapi

**Owns:** reading OpenAPI 3.0/3.1 files (`spec.h`): `loadSpec` parses a YAML or JSON file into an
order-preserving `nlohmann::ordered_json` tree, loads the relative files its `$ref`s name, and
`resolve` follows `$ref` chains. `importSpec` (`import.h`) maps a loaded spec to a `core::Collection` (folders per first tag, requests per
operation, `{{var}}` placeholders, `servers` as `base_url` + environments, `security` as auth with secret
variables); no scripts. `exportSpec` (`export.h`) maps a collection or one folder to an OpenAPI 3.1 document (YAML or JSON): folders as tags, servers from `{{var}}` prefixes and literal origins, path/query/header parameters, example bodies, auth as `securitySchemes`; it never writes credentials, secret values or URL user info (values of credential-looking header, query and form names and JSON body members are not used as examples; raw bodies are exported as typed).

User-facing rules, warnings and limits are in [docs/openapi.md](../../docs/openapi.md).

**Must not:** include or link Qt; touch the network; read any file outside the spec's folder.
Depends on `mr_core` (collection model, URL encoding), yaml-cpp and nlohmann/json only; it does not
depend on `mr_storage`.

**Safety rules** (the spec file is untrusted):
- Files above `LoadLimits::maxFileBytes` (64 MB) are refused; the error text is fixed.
- The file is parsed through yaml-cpp's event API straight into JSON (no yaml-cpp node tree), each
  value charged to `maxNodes` (2,000,000) as it appears; mapping keys are not charged as values.
  Aliases are expanded and charged, and an anchored value's kept copy is charged too. A hostile file
  stops at the first value past the limit with "The document is too large or too deeply nested";
  so does nesting beyond 1,000 levels (or yaml-cpp's own 500).
- Bytes of every produced string scalar and key (alias expansions included) are charged to
  `maxExpandedBytes` (512 MB): "The document expands to more than 512 MB". Running out of memory is
  an error ("Not enough memory to load the spec"), never an exception. Both budgets are shared by
  all files; `maxTotalBytes` (256 MB) caps bytes read. Duplicate mapping keys: the last wins, at
  the first one's position.
- `$ref` to a URL (`scheme:` with 2+ letters, or `//host`) is never followed. A file `$ref` must be
  relative, stay inside the folder after `lexically_normal`/`weakly_canonical`, and pass through no
  symlink; otherwise it is "not followed". At most `maxFiles` (256) files are loaded.
- `resolve` follows at most 64 hops and reports a revisited `$ref` node (or the 64th hop) as a cycle.

**YAML to JSON:** yaml-cpp reads JSON too. Quoted and block scalars (yaml-cpp tag `!`) and `!!str`
stay strings, so `"012"` is a string. Plain scalars follow the YAML 1.2 core schema: `null`, `Null`,
`NULL`, `~` and empty are null; `true`/`false` in three cases are booleans; `[-+]?[0-9]+`, `0x…`
and `0o…` are integers (so `012` is 12; beyond 64 bits it falls to float, or a string out of double
range); decimal and exponent forms are floats. `.inf` and `.nan` stay strings (JSON has no
infinity). Non-scalar mapping keys become `<complex key N>` (N counts per mapping); `<<` merge keys are not expanded.

**Public entry points** (namespace `mr::openapi`): `loadSpec`, `resolve`, `Spec`, `LoadLimits`,
`LoadResult`, `Problem`, `Resolved`, `Json`, `importSpec`, `ImportResult`, `exportSpec`, `ExportResult`, `Format`.

**Test:** `build/dev/tests/mr_openapi_tests` (sources and fixtures in `tests/openapi`).
