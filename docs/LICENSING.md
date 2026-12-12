# Licensing of SkyPC port

The port is a fork of FFCCEOT-Recomp and is therefore distributed under **GPL-3.0-or-later** (`LICENSE`).
This is required, not a choice: FFCCEOT-Recomp and melonDS are both GPL-3.0.

| Component | Source | License | How used | Obligations |
|---|---|---|---|---|
| FFCCEOT-Recomp (recompiler, runtime, UI shell) | github.com/JonathanDC64/FFCCEOT-Recomp | GPL-3.0 | forked into this repo | keep GPL-3, keep copyright notices and `NOTICE.md`, mark our changes, publish source of releases |
| melonDS 1.1 (+ blip-buf, fatfs, libslirp, teakra) | github.com/melonDS-emu/melonDS | GPL-3.0 (parts permissive) | git submodule, linked into binary | ship license texts + source offer |
| SDL3 | libsdl.org | zlib | fetched at build; offscreen driver patched (`third_party/CMakeLists.txt`) | none beyond notice; altered source marked `ffcc patch` |
| RmlUi | github.com/mikke89/RmlUi | MIT | fetched at build | ship notice |
| FreeType | freetype.org | FTL | fetched at build | credit in docs |
| Cinzel, Alegreya Sans | fonts | OFL-1.1 | UI fonts (to be replaced by our own choice) | ship OFL text |
| Jersey 10 (+ derived Bold) | github.com/scfried/soft-type-jersey (via google/fonts); Bold made by `tools/make_bold_font.py` (no reserved font name) | OFL-1.1 | pixel font of the native game windows, HUD and menus | ship OFL text (covers both) |
| Material Symbols | Google | Apache-2.0 | icons | ship notice |
| UI code from Dusklight | TwilitRealm/dusklight | CC0 | adapted (also the achievements system and window: `game/src/achievements.*`, `ui/achievements_window.*`) | none |
| Recomp Achievements channel (protocol only, **no code copied**) | github.com/elripalda/RecompAchievements docs/SPEC.md | its own "Recomp Achievements License 1.0" (not GPL-compatible: launchers need permission), so its library is **not linked** | `game/src/rl_channel.cpp` is our own GPL implementation of the published message format (JSON lines over `RL_SESSION`); `tools/recomp-achievements.json` is our list in their format | none; "Supports Recomp Achievements" may be said |
| eos-eu-speedup (idea + patch sites only, no code copied) | github.com/steph-lion/eos-eu-speedup | MIT (C/asm), GPL-3.0 (scripts) | which game functions to shorten for dungeon/text speed (`game/src/speed_hooks.cpp`, hooks.txt "Speed") | credit (kept in speed_hooks.cpp) |
| SkyTemple community patches DisableTips, NoWeatherStop (Frostbyte0x70/EoS-asm-patches), ReduceJumpcutPauseTime (Cipnit), FastChimecho (SkyTemple anonymous_asm_mods), MoveShortcuts (Frostbyte; idea + the move path's address), CompleteTeamControl v1.2.4 (Cipnit), AddExperienceShare, PushAllies, DisarmOneRoomMonsterHouses (SkyTemple anonymous_asm_mods), PartnersTriggerHiddenTraps (Cipnit), PitfallTrapTweak (Adex), ChooseStarter (SkyTemple anonymous_asm_mods; idea only), SameTypePartner (Frostbyte) - behaviour only, re-done as hooks | github.com/SkyTemple/skytemple-files, github.com/Frostbyte0x70/EoS-asm-patches | GPL-3.0 | patch sites and replaced instructions (`game/src/speed_hooks.cpp`, hooks.txt "Fewer pauses") | credit (in speed_hooks.cpp) |
| LLVM clang/lld | llvm.org | Apache-2.0 + LLVM exception | bundled to compile on user's PC | ship notice |
| pmdsky-debug (reference only) | UsernameFodder/pmdsky-debug | GPL-3.0 | we take only facts: addresses, names, struct layouts | GPL-compatible; credit |
| pmd-sky (pret) | pret/pmd-sky | MIT-style repo; game code is Nintendo/Chunsoft IP | developer-only: build output used to extract addresses/names; never shipped | commit facts only |
| NumPy, Pillow (developer tools only) | numpy.org, python-pillow.org (via `uv run --with`) | BSD-3-Clause / MIT-CMU (HPND) | `tools/picture_sheets.py` and the image tools in `tools/` (edge_band_scan, gen_start_art, ...); never shipped | none |
| skytemple-files (developer tool only) | github.com/SkyTemple/skytemple-files (pip, in a throwaway venv) | GPL-3.0 | `tools/eos_decompile_scripts.py` decompiles the user's ROM scripts to ExplorerScript for research; never shipped, output never committed | none (GPL-3 compatible) |
| libntr, pokeplatinum, ssrecomp | reference clones in `ref/` | MIT / GPL-3 | read only, **no code copied** | none; if code is ever copied, add it here first |
| Python 3 standard library (online service only) | python.org; the `python:3.12-slim` container image | PSF-2.0 (GPL-compatible) | `server/skypc_online.py` runs on it; run by the server owner, never part of a release | none (not distributed) |
| Rust toolchain, cargo-deny, cargo-audit, cargo-fuzz (developer tools only, `server-rs/`) | rust-lang.org; EmbarkStudios/cargo-deny; rustsec/cargo-audit; rust-fuzz/cargo-fuzz; installed in the dev container (`container/dev.Containerfile`) | MIT OR Apache-2.0 (all four) | build, lint, licence and advisory checks of the Rust online server; never shipped. every direct dependency of `skypc-server` gets its own row here | none |
| serde (`skypc-server`) | crates.io/crates/serde | MIT OR Apache-2.0 | derive-based config deserialisation in the Rust online server (`server-rs/src/config.rs`) | none (not distributed; licence texts kept if ever shipped) |
| toml (`skypc-server`) | crates.io/crates/toml | MIT OR Apache-2.0 | parses the server config file (`server-rs/src/config.rs`) | none (not distributed; licence texts kept if ever shipped) |
| axum (`skypc-server`) | crates.io/crates/axum | MIT | HTTP routing, the signed-request middleware and `AuthedKey` extractor (`server-rs/src/auth.rs`) | none (not distributed; licence texts kept if ever shipped) |
| ed25519-dalek (`skypc-server`) | crates.io/crates/ed25519-dalek | BSD-3-Clause | Ed25519 `verify_strict` of signed requests (`server-rs/src/auth.rs`); v3 (curve25519-dalek 5, clear of RUSTSEC-2026-0620) | none (not distributed; licence texts kept if ever shipped) |
| sha2 (`skypc-server`) | crates.io/crates/sha2 | MIT OR Apache-2.0 | body hash and key id of signed requests (`server-rs/src/auth.rs`) | none (not distributed; licence texts kept if ever shipped) |
| serde_json (`skypc-server`) | crates.io/crates/serde_json | MIT OR Apache-2.0 | JSON error bodies (`server-rs/src/auth.rs`) | none (not distributed; licence texts kept if ever shipped) |
| rusqlite with bundled SQLite (`skypc-server`) | crates.io/crates/rusqlite, crates.io/crates/libsqlite3-sys; sqlite.org (amalgamation compiled in by the `bundled` feature) | MIT (rusqlite, libsqlite3-sys); SQLite itself is public domain | the on-disk store: keys, tags, friends, blocks, reports, bans (`server-rs/src/store.rs`) | none (not distributed; licence texts kept if ever shipped) |
| hmac (`skypc-server`) | crates.io/crates/hmac | MIT OR Apache-2.0 | HMAC-SHA-256 of the stateless registration challenge (`server-rs/src/register.rs`) | none (not distributed; licence texts kept if ever shipped) |
| rand (`skypc-server`) | crates.io/crates/rand | MIT OR Apache-2.0 | OS-seeded generator for tag numbers and the challenge secret (`server-rs/src/store.rs`, `server-rs/src/register.rs`) | none (not distributed; licence texts kept if ever shipped) |
| unicode-normalization (`skypc-server`) | crates.io/crates/unicode-normalization | (MIT OR Apache-2.0) AND Unicode-3.0 | NFKC normalisation of player names before checking and comparing them (`server-rs/src/tags.rs`) | none (not distributed; licence texts kept if ever shipped) |
| tokio (`skypc-server`) | crates.io/crates/tokio | MIT | `sync::oneshot` replies from the store's writer thread to async handlers (`server-rs/src/store.rs`), the server runtime, the TCP listener and the relay's UDP socket (`server-rs/src/run.rs`, `server-rs/src/relay/serve.rs`); also the test runtime | none (not distributed; licence texts kept if ever shipped) |
| curve25519-dalek (`skypc-server`) | crates.io/crates/curve25519-dalek | BSD-3-Clause | X25519 (`MontgomeryPoint`) for the relay's per-connection MAC key (`server-rs/src/relay/session.rs`); already in the tree through ed25519-dalek | none (not distributed; licence texts kept if ever shipped) |
| socket2 (`skypc-server`) | crates.io/crates/socket2 | MIT OR Apache-2.0 | the relay's UDP socket with configured receive/send buffers (`server-rs/src/run.rs`) | none (not distributed; licence texts kept if ever shipped) |
| tracing, tracing-core (`skypc-server`) | crates.io/crates/tracing | MIT | log events; our own line subscriber writes them to stderr (`server-rs/src/logging.rs`), counters only for the relay | none (not distributed; licence texts kept if ever shipped) |
| hyper-util (`skypc-server`) | crates.io/crates/hyper-util | MIT | HTTP/1.1 connection serving with a header-read timeout (`TokioTimer`) for the API (`server-rs/src/http.rs`); already in the tree through axum | none (not distributed; licence texts kept if ever shipped) |
| tower-service (`skypc-server`) | crates.io/crates/tower-service | MIT | the `Service` trait to make one connection's service with its peer address (`server-rs/src/http.rs`); already in the tree through axum | none (not distributed; licence texts kept if ever shipped) |
| libfuzzer-sys (`skypc-server-fuzz`, fuzz targets only) | crates.io/crates/libfuzzer-sys (bundles LLVM libFuzzer) | (MIT OR Apache-2.0) AND NCSA (libFuzzer) | the `cargo fuzz` targets `server-rs/fuzz/fuzz_targets/relay_wire.rs` and `relay_packet.rs`; its own workspace, never part of the server build | none (developer tool, never shipped) |
| tokio, tower, futures-util (`skypc-server` dev-dependencies) | crates.io/crates/tokio; crates.io/crates/tower; crates.io/crates/futures-util | MIT; MIT; MIT OR Apache-2.0 | test runtime and `ServiceExt::oneshot` in `server-rs/tests/auth.rs`; test builds only | none (tests only, never shipped) |

## Rules
1. No ROM, no ROM-derived data, no generated C, no Nintendo/Spike Chunsoft/Square Enix art or fonts in repo or releases.
2. FFCC-specific assets, the Wii-disc code, site/ and the FFCC names were removed from the fork. Internal file names
   (`cfie.sav`, `cfie.nds`, `libcfie_game.so`, `cfie_hooks.cpp`) and `ffcc_*` identifiers are kept so existing data folders keep working.
3. Any new dependency or copied snippet gets a row above before it is merged. Only GPL-3-compatible licenses.
4. Release builds include `licenses/` with all texts and a link to the exact source commit.
5. `tools/check_no_game_data.py` stays in CI.
6. The name "Pokémon" is a trademark; use a neutral project name for the release (SkyPC).
