# Rime Configuration

| Setting | Default | Behavior |
|---|---|---|
| `engines.rime.schema` in `core.toml` | Empty string | Selects the named schema when creating sessions. Empty delegates to librime. Reloading a changed value clears existing sessions. |
| System data | `/usr/share/rime-data/` | Distribution schemas and dictionaries |
| User data | `<HostHello.data_dir>/rime/` | User overrides, dictionaries and generated deployment files |
