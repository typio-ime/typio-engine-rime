# librime Integration

Typio launches the Rust worker described by `typio-engine-rime.toml`.
The worker publishes its schema before opening librime. The daemon can
therefore discover settings without initializing dictionaries.

## Sessions

The host supplies an input context ID with each focus and key request.
`Engine` in [main.rs](../../src/main.rs) maps these IDs to librime sessions
and tracks Shift presses per context. A lone Shift toggles ASCII mode.
A changed [schema setting](../reference/rime-config.md) invalidates existing
sessions so the next request opens the selected schema.

## Input and output

The worker translates Typio modifiers into librime masks before dispatch.
It copies preedit segments, candidates and selection into a composition
snapshot, sends committed text separately and reports the active mode.
Only the worker calls the [librime bindings](../../src/rime_ffi.rs).
The host exchanges owned Engine Protocol v2 records over fd 3.
