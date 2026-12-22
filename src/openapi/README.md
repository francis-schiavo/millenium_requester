# mr_openapi

**Owns:** reading OpenAPI 3.0/3.1 files (`spec.h`): `loadSpec` parses a YAML or JSON file into an
order-preserving `nlohmann::ordered_json` tree, loads the relative files its `$ref`s name, and
`resolve` follows `$ref` chains. Later tasks add example generation, import mapping and export.

**Must not:** include or link Qt; touch the network; read any file outside the spec's folder.
Depends on `mr_core` (nothing from it is used yet), yaml-cpp and nlohmann/json only; it does not
depend on `mr_storage`.

**Safety rules** (the spec file is untrusted):
- Files above `LoadLimits::maxFileBytes` (64 MB) are refused; the error text is fixed.
- YAML aliases are expanded while counting produced values against `maxNodes` (2,000,000), so an
  alias bomb stops early with "The document is too large or too deeply nested". Nesting deeper than
  512 levels is refused the same way. The budget is shared by all files of one spec.
- `$ref` to a URL (`scheme:` with 2+ letters, or `//host`) is never followed. A file `$ref` must be
  relative, stay inside the folder after `lexically_normal`/`weakly_canonical`, and pass through no
  symlink; otherwise it is "not followed". At most `maxFiles` (256) files are loaded.
- `resolve` follows at most 64 hops and reports a revisited `$ref` node (or the 64th hop) as a cycle.

**YAML to JSON:** yaml-cpp reads JSON too. Quoted and block scalars (yaml-cpp tag `!`) and `!!str`
stay strings, so `"012"` is a string. Plain scalars follow the YAML 1.2 core schema: `null`, `Null`,
`NULL`, `~` and empty are null; `true`/`false` in three cases are booleans; `[-+]?[0-9]+`, `0x…`
and `0o…` are integers (so `012` is 12; beyond 64 bits it falls to float, or a string out of double
range); decimal and exponent forms are floats. `.inf` and `.nan` stay strings (JSON has no
infinity). Non-scalar mapping keys become `<complex key N>`; `<<` merge keys are not expanded.

**Public entry points** (namespace `mr::openapi`): `loadSpec`, `resolve`, `Spec`, `LoadLimits`,
`LoadResult`, `Problem`, `Resolved`, `Json`.

**Test:** `build/dev/tests/mr_openapi_tests` (sources and fixtures in `tests/openapi`).
