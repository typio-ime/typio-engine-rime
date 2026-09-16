# typio-engine-rime

The [Rime](https://rime.im/) input engine for the
[Typio](https://github.com/typio-ime/typio) input method framework, packaged as a
standalone engine executable.

It builds to `typio-engine-rime`, which a Typio host starts as an
out-of-process engine from the `typio-engine-rime.toml` manifest.

## Building

Requires the [Typio](https://github.com/typio-ime/typio) engine ABI
(provides `typio-engine-abi.pc`) and `librime`.

```sh
meson setup build
ninja -C build
ninja -C build install
```

If libtypio is not installed system-wide, build `typio-core` in a local Typio
workspace and point pkg-config at its in-tree output. Build `typio-core`
**directly** (not just the host) so the cdylib lands at
`target/<profile>/libtypio.so`, the path the generated `typio-engine-abi.pc`
declares as its `libdir`:

```sh
# Debug (matches a `cargo build` host):
cargo build -p typio-core --manifest-path /path/to/typio/Cargo.toml
PKG_CONFIG_PATH=/path/to/typio/target/debug meson setup build

# Release:
cargo build --release -p typio-core --manifest-path /path/to/typio/Cargo.toml
PKG_CONFIG_PATH=/path/to/typio/target/release meson setup build
```

The engine binary records a `RUNPATH` into `target/<profile>/` and loads
`libtypio.so` from there — no install needed.

Re-run `cargo build -p typio-core` after every `typio-core` change. Building
the host alone only refreshes `target/<profile>/deps/libtypio.so`, which the
engine does not consult; a stale `target/<profile>/libtypio.so` will mask
edits. See the Typio [Developer Setup](https://github.com/typio-ime/typio/blob/main/crates/typio-core/docs/dev/setup.md) for the full workflow.

### Local debugging run

For quick iteration, point the Typio host at the Meson build directory, which
contains the generated manifest:

```sh
meson setup build
ninja -C build
PATH="$PWD/build:$PATH" typio --engine-dir "$PWD/build" --list
```

Packaged Typio hosts discover system-installed engines from
`<prefix>/<datadir>/typio/engines`. Development engine directories are explicit
runtime overrides via `--engine-dir` or `TYPIO_ENGINE_PATH`.

## Configuration

The engine reads settings from the Typio host config under `[engines.rime]`:

| Key | Default | Description |
|-----|---------|-------------|
| `schema` | `""` | Schema id to use (e.g. `luna_pinyin`). |
| `shared_data_dir` | `/usr/share/rime-data` | System Rime data directory. |
| `user_data_dir` | `<typio-data-dir>/rime` | Per-user Rime directory for `*.custom.yaml` and build output. |

## Tests

```sh
meson setup build -Dbuild_tests=true
meson test -C build
```

The integration test starts the freshly built engine executable through the same
host-loader path Typio uses, so it exercises the real engine process boundary.
It needs `librime` and the system `rime-data` package.

## ABI

This engine targets Typio Engine Protocol and links the libtypio engine
ABI headers for engine-facing types and helper functions. Pre-1.0: rebuild
against each libtypio release.
