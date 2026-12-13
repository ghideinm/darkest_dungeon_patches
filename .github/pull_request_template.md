## Summary

- Briefly describe what this PR changes and why.

## Verification Checklist

- [ ] Commit messages follow Conventional Commits (`commitlint` passes)
- [ ] `pnpm check` passes (`ruff`, `clang-format`, and `clang-tidy` with 0 warnings)
- [ ] `uv run --locked manage.py verify_release` passes
- [ ] `uv run --locked manage.py test` passes (and Windows fixtures checked if touching Windows native code)
- [ ] No commercial game files, saves, or hardcoded local paths were introduced
- [ ] Native instruction guards and non-fatal fallback invariants remain intact (if touching `src/native/`)
