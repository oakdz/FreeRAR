# Legacy C++ prototype (parity oracle)

This directory holds the original C++17 prototype of FreeRAR (libarchive + a
hand-written AES/ZipCrypto ZIP engine + Qt Widgets shell) that was built before
the architecture switch to Rust. It is **not** part of the shipped product.

It remains here as a behavioural reference while the Rust implementation in
`crates/` and `gui/` reaches full feature parity. The Rust core already passes
the original 91-assertion CLI suite (`tests/run_tests.sh`) with `FREERAR` set
to the `frar` binary, and the native ZIP crypto is cross-checked against
`tests/zip_crypto_ref.py`.

Do not add features here; port fixes to the Rust crates and the QML shell.
