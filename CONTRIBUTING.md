# Contributing

Thanks for helping. Bug reports, docs fixes and code are all welcome. Look for issues labelled
`good first issue`; each states its scope and a "done when" so you can pick one up cold.
Please read the [Code of Conduct](CODE_OF_CONDUCT.md) first.

## Build and test

Prerequisites are in the [README](README.md#build). From the repository root:

```sh
cmake --preset dev          # Debug build in build/dev
cmake --build --preset dev
ctest --preset dev          # runs headless (QT_QPA_PLATFORM=offscreen)
```

The `ci` preset (RelWithDebInfo, `MR_WARNINGS_AS_ERRORS=ON`) is what CI builds; use it to check
that your change is warning-free. The `release` preset (Release, warnings as errors) is what the
release workflow builds and packages; see [docs/releasing.md](docs/releasing.md). Skins are
described in [docs/skins.md](docs/skins.md).

Tests live in `tests/core`, `tests/http` and `tests/ui` (GoogleTest, one executable per
module). They never touch the internet: HTTP tests talk to the in-process server in
`tests/support/test_server.h` on 127.0.0.1. In UI tests, wait for asynchronous results with the
`waitFor` helper (built on `QTest::qWaitFor`). Do not use `QTRY_*`: inside GoogleTest their
failures are silently ignored.

## Code style

- Formatting is `.clang-format` (LLVM base, 4 spaces, 100 columns). Run
  `clang-format -i` on changed files; CI fails on unformatted code in `src` and `tests`.
- `.clang-tidy` enforces naming: classes `CamelCase`; functions, variables and members
  `camelBack`; private and protected data members get a trailing underscore (`scopes_`).
  CI runs clang-tidy on `src` with warnings as errors.
- Every public class and function has a `///` Doxygen comment.
- Headers go in `src/<module>/include/mr/<module>/`, sources in `src/<module>/src/`,
  namespaces `mr::core`, `mr::http`, `mr::ui`.
- Keep the layering: no Qt in `core` or `http`, network access only in `http`
  (see [docs/architecture.md](docs/architecture.md)).

## Sign your commits (DCO)

Every commit needs a `Signed-off-by:` line, added with `git commit -s`. It certifies the
[Developer Certificate of Origin](https://developercertificate.org/): you wrote the change or
have the right to submit it under the project's MIT licence. You keep the copyright to your
contribution; there is no contributor licence agreement to sign.

## Pull requests

1. Fork, branch from `main`, keep the change small and focused.
2. Add or update tests and docs with the code.
3. Make sure `ctest --preset dev` passes and your code is formatted.
4. Open a PR and fill in the template. CI (format, Linux, Windows) must be green; the macOS job
   is allowed to fail.

## AI agents

Using an AI coding agent is welcome. [AGENTS.md](AGENTS.md) is the shared guide for agents and
people alike; the same rules, DCO sign-off and review standards apply to agent-written changes,
and you are responsible for what you submit.
