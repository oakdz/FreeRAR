## Summary

<!-- What does this change and why? Link related issues with "Closes #123". -->

## Area

- [ ] CLI (`crates/freerar-cli`)
- [ ] Core engine (`crates/freerar-core`)
- [ ] FFI (`crates/freerar-ffi`)
- [ ] GUI (`gui/`)
- [ ] Packaging / CI
- [ ] Documentation

## Checklist

- [ ] `cargo fmt --all` and `cargo clippy --all-targets -- -D warnings` are clean
- [ ] `make test` passes (cargo unit tests + 91 legacy CLI assertions + CLI suite)
- [ ] `make test-gui` runs and the offscreen QML smoke passes (for GUI changes)
- [ ] Tests added/updated for the change (`tests/cli_tests.sh`, Rust unit tests, or `tests/gui_smoke.cpp`)
- [ ] Documentation updated (`--help`, `docs/CLI.md`, `docs/man/frar.1`, `docs/FORMATS.md`, `docs/USER-GUIDE.md`, `CHANGELOG.md` as applicable)
- [ ] No passwords or secrets are logged; `SecretString` is used for new password fields
- [ ] Unsafe code only in the documented FFI/time-helper locations

## Notes for reviewers

<!-- Anything load-bearing: trade-offs, platform caveats, screenshots for GUI changes. -->
