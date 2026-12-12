# Development Setup

Follow the [build instructions](../../README.md) with the stable Rust toolchain.
Link with librime and install a schema under `/usr/share/rime-data/`. A working keyboard must be able to select a schema.

```bash
cargo fmt -- --check
cargo clippy --locked --all-targets -- -D warnings
cargo test --locked --all-targets
cargo build --locked --release
typio-engine-check ./typio-engine-rime.toml --model-dir tests/schema
```

The checker and daemon use the repository manifest for development. They
search `target/release` before `target/debug`, so rebuild the release binary
before checking changes. The worker uses Engine Protocol v2 on fd 3.
