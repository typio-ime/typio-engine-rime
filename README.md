# typio-engine-rime

The [Rime](https://rime.im/) input engine for the
[Typio](https://github.com/typio-ime/typio) input method framework, packaged as a
standalone engine executable.

It builds to `typio-engine-rime`, which a Typio host starts as an
out-of-process engine from the `typio-engine-rime.toml` manifest.

## Build and run

Install Rust, librime development files and a Rime schema such as Luna Pinyin. On Debian or Ubuntu install `librime-dev` and `rime-data-luna-pinyin`.

```sh
cargo build --release --locked
typio --engine-dir "$PWD"
```

For system packages, install `target/release/typio-engine-rime` under
`<prefix>/libexec/typio/engines/`, copy `typio-engine-rime.toml` unchanged to
`<prefix>/share/typio/engines/`, and merge `data/icons/` into
`<prefix>/share/icons/`. Match the daemon's compiled install directories.

## Configuration

Use the [schema setting](docs/reference/rime-config.md) to choose a starting
schema. The [packaging guide](docs/how-to/package-for-distribution.md)
includes staging and validation commands.

## License

[MIT](LICENSE)
