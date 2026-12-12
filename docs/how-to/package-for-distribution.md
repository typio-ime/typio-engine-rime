# How to Package the Engine for Distribution

Install the [build prerequisites](../../README.md) and build the worker.
Set `DESTDIR` to an empty staging directory. Use the same prefix and libexec
directory as the Typio daemon.

```bash
cargo build --locked --release
prefix="${DESTDIR:?set DESTDIR}/usr"
install -Dm755 target/release/typio-engine-rime "$prefix/libexec/typio/engines/typio-engine-rime"
install -Dm644 typio-engine-rime.toml "$prefix/share/typio/engines/typio-engine-rime.toml"
cp -R data/icons "$prefix/share/"
```

Check the staged files before packaging them.

```bash
TYPIO_ENGINE_LIBEXEC_DIR="$prefix/libexec/typio/engines" \
  typio-engine-check "$prefix/share/typio/engines/typio-engine-rime.toml" --package "$prefix/share" --model-dir tests/schema
```
