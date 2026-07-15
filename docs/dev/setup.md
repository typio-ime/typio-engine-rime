# Setup

## Dependencies

- `meson` (≥ 1.0) and `ninja`
- `pkg-config`
- `librime` development files
- The Typio engine ABI (`typio-engine-abi.pc` and `libtypio-core`)

## Build

Build `typio-core` from the Typio workspace first when libtypio is not
installed system-wide. Adjust `/path/to/typio` for your checkout.

```sh
cargo build --release -p typio-core --manifest-path /path/to/typio/Cargo.toml
export PKG_CONFIG_PATH=/path/to/typio/target/release:$PKG_CONFIG_PATH
meson setup build
ninja -C build
```

To also build the integration tests, append `-Dbuild_tests=true` to the
`meson setup` command.

## Development Run

With a release build of the Typio workspace:

```sh
LD_LIBRARY_PATH=/path/to/typio/target/release \
  /path/to/typio/target/release/typio --verbose \
  --engine-dir "$PWD/build"
```

The build directory contains `typio-engine-rime` and its development manifest.
The manifest starts `./typio-engine-rime` relative to that directory.

## Rime configuration paths

The engine expects two directories at runtime:

- **Shared data** — system schemas and default settings (e.g.
  `/usr/share/rime-data`).
- **User data** — personal overrides and build output, defaulting to
  `<typio-data-dir>/rime` (often `~/.local/share/typio/rime/`).

Override them in the Typio host configuration:

```toml
[engines.rime]
schema = "luna_pinyin"
user_data_dir = "~/.local/share/typio/rime"
```

See the [Rime Engine Configuration reference](../reference/rime-config.md) for
the full list of keys.

## Running tests

```sh
meson test -C build --print-errorlogs
```

The integration test suite (`suite: integration`) exercises the real IPC
boundary by starting the freshly built engine the same way a Typio host does.
It requires system Rime data and a network-free deploy environment.

To skip integration tests and run only the fast unit tests:

```sh
meson test -C build --no-suite integration --print-errorlogs
```
