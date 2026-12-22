## What and why

<!-- One or two sentences. Link the issue: Closes #123 -->

## Checklist

- [ ] `ctest --preset dev` passes
- [ ] Code is formatted (`clang-format`) and public API has `///` comments
- [ ] Tests and docs updated
- [ ] Commits are signed off (`git commit -s`)
- [ ] No Qt in `core`/`http`, no network outside `http`, tests do not touch the internet
