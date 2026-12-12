# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.3.5] - 2026-12-12

### Changed

- Install the worker in Typio's libexec directory and use the same bare command in the development and installed manifests.
- Apply the configured schema to new sessions and surface initialization failures. Remove unused directory settings and the obsolete C worker, build files and tests.

## [0.3.3] - 2026-09-16

### Added

- **Rust process protocol migration.** Replaced the legacy C ABI engine
  with a native Rust process binary speaking `typio-engine-protocol` over
  isolated Unix stream framing (ADR-0046).
- **Inactive schema discovery.** The worker publishes Rime's typed config
  fields in EngineHello before constructing librime, allowing the host and
  settings clients to inspect the schema without activating Rime.

### Fixed

- **Empty mode id before first session.** `get_active_mode` returned a default
  mode with `id = ""` when no session existed yet (deploy still running). The
  framework silently drops empty ids, leaving the host indicator blank until
  the first successful key press after deploy. The engine now caches a
  provisional mode built from the configured schema id so the host always
  receives a non-empty mode id.
- **Mode not published after deploy.** When librime's deploy finished
  asynchronously, the engine became READY but never published its mode to the
  host. If a context was already focused, the engine now eagerly creates a
  session and publishes the mode in the deploy-success notification handler.
- **Availability reply carries mode.** The `availability` worker request now
  appends an `ACTIVE_MODE` line so the host can detect readiness and current
  mode in a single round-trip, without waiting for the next `process-key`.

### Changed

- **ABI compatibility gate.** The worker validates the engine's exported ABI
  version before reading schema metadata or constructing librime state.

- **Host-managed candidate selection.** Rime now marks candidate menus with
  host-managed navigation, Space commit, and digit-pick flags, and implements
  `commit_candidate` through librime's current-page selection API. Hosts can
  move the highlighted candidate locally for arrow-key navigation while still
  committing the candidate the user actually sees.
- **Process-backed Rime modes.** Rime now exposes native and Latin modes through
  the process engine protocol, so hosts can switch back to native composition
  and show the candidate panel again.

## [0.3.2] - 2026-06-23

### Fixed

- **Engine info language aligned with manifest.** `typio_rime_engine_info.language`
  now reports `zh` to match the manifest's `language = "zh"` (was `zh_CN`, a
  POSIX locale code rather than an IETF tag). Hosts read metadata from the
  manifest, so this is cosmetic when queried via the C ABI, but keeps the two
  sources of truth in agreement.

## [0.3.1] - 2026-06-19

### Changed

- `worker_main.c` is now byte-identical to the shared harness used by the
  other engine workers: the protocol hello engine_type is derived from
  `TypioEngineInfo.type` instead of being hard-coded, and the safer
  teardown comment is generalized (the librime-specific wording now lives
  only in the commit message).

## [0.3.0] - 2026-06-13

### Added

- Declare supported languages in the manifest
  (`languages = ["zh-Hans", "zh-Hant"]`) for language-first switching
  (typio-linux ADR-0031). The legacy single `language` key is kept for
  older hosts.

### Changed

- Report the active keyboard mode after every mode-affecting request: the
  worker now appends an `ACTIVE_MODE` line to `process-key`, `set-active-mode`,
  `reset`, and `focus-in` replies, so the host's indicator and tray track
  Rime's internal mode (中/英, schema) over the IPC boundary.
- `MODE` / `ACTIVE_MODE` lines now carry a trailing `salience` field
  (`0` quiet, `1` notable) after `is_active`, preserving the engine's on-focus
  auto-reveal intent.

### Fixed

- Worker no longer crashes on shutdown once a session has been created. Teardown
  now runs deactivate → free instance → free engine: deactivate joins librime's
  async deployer and detaches its notification handler (so it can't race the
  host freeing the instance — a double-free), and freeing the instance before
  the engine lets each context's session destructor run while librime and the
  engine state are still alive (previously a use-after-free / `destroy_session`
  after `RimeFinalize`).

## [0.2.0] - 2026-06-06

### Changed

- Build and package Rime as a direct engine executable
  (`typio-engine-rime`) with a `typio-engine-rime.toml` manifest instead of a
  shared engine library.
- Install the private worker under `<libexecdir>/typio/engines` and the
  manifest under `<datadir>/typio/engines`. Installed manifests contain the
  absolute worker path.

## [0.1.4] - 2026-06-04

### Changed

- **Packaging guidance for staged installs.** Document Meson `--destdir`
  staging, expected package artifacts, explicit staging validation, and the
  required runtime role of `libcurl`.
- **Explicit development engine directory.** Update local debugging docs to
  use an explicit `--engine-dir` override instead of relying on implicit
  user-directory discovery.

## [0.1.3] - 2026-06-05

### Fixed

- **Null context guard in `typio_rime_get_session`.** Added `!ctx` check
  before calling `typio_input_context_get_property`, preventing SIGSEGV
  when the engine is queried with a null input context during early
  initialization.

## [0.1.2] - 2026-06-03

### Fixed

- Report `TypioEngineAvailability` during Rime deployment/setup and consume
  keys while not ready, preventing raw key leakage during focus-time warm-up.

## [0.1.1] - 2026-06-02

### Fixed

- Fix icon installation path to conform to the freedesktop/XDG icon-theme
  specification. Icons are now installed under `<datadir>/icons/hicolor/`
  instead of `<datadir>/data/icons/hicolor/`, so they are discoverable by
  standard icon lookups regardless of install prefix (`~/.local`, `/usr/local`,
  `/usr`, etc.).

## [0.1.0] - 2026-06-02

## [0.0.4] - 2026-06-01

### Fixed

- Fix bare Shift key during composition leaving stale preedit. The engine now
  explicitly handles bare Shift press/release instead of relying on librime's
  schema-dependent `key_binder`. On Shift release (when no other keys were pressed
  during the hold), the engine commits the raw preedit text (e.g., typed pinyin),
  clears the composition, and toggles `ascii_mode` via librime's `set_option` API.
  This prevents the candidate panel from disappearing while the preedit remains
  underlined and unresponsive to subsequent input.

- Fix Shift+symbol keys (e.g., Shift+/ → `?`, Shift+' → `"`) producing wrong
  punctuation during composition. The engine now passes the effective keysym
  directly to librime instead of remapping to `base_keysym`, so the punctuator
  receives the correct shifted character for `half_shape` lookup.

## [0.0.3] - 2026-06-01

### Fixed

- Fix indicator garbled text for schema names longer than 7 UTF-8 bytes.
  `display_label` buffer increased from 8 to 128 bytes; `snprintf` was
  truncating multi-byte sequences mid-character, producing invalid UTF-8 that
  rendered as .notdef glyphs (tofu) in the panel. (ADR-0016 in typio-wayland)

## [0.0.2] - 2026-05-30

### Added

- Schema resolution with automatic fallback to an available schema when the
  configured schema is missing; the resolved schema is persisted back to config.
- Engine `deactivate` hook support in base operations.
- New test coverage for invalid configured schema fallback.

### Changed

- Internal naming: renamed `TypioRimeModeBuf` and related symbols to
  `TypioRimeStatusBuf` for consistency with framework terminology.

### Fixed

- Test build: use `libtypio_dep` instead of removed `typio_abi_dep` in
  `tests/meson.build`.

## [0.0.1] - 2026-05-29

### Added

- Initial release of the Rime input engine for the Typio framework, building
  to `libtypio_engine_rime.so` and discovered by hosts under
  `<libdir>/typio/engines`.
- Configuration via the Typio host config `[engines.rime]` section
  (`schema`, `shared_data_dir`, `user_data_dir`).
- Symbolic mode-indicator icons installed under the hicolor icon theme:
  `typio-rime-symbolic` (Chinese input mode) and `typio-rime-latin-symbolic`
  (Latin/ASCII input mode).
