# Online server and account Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A player who turns online on gets an account on our own server, and the item history the ledger commits at each
save reaches it; with online off or the server gone, play is unchanged.

**Architecture:** A small Python service (standard library only: HTTP+JSON, SQLite) in `server/`. In the client, a pure
unit decides what still has to be sent from a committed `ledger::State` and a small "acknowledged" file beside the save;
a thread of its own talks to the server through one HTTP helper (system curl, WinHTTP). The ledger file is the queue.

**Tech Stack:** C++20 (port), Python 3.12 standard library (server, tests), SQLite, CMake/ctest, `tools/scenario_test.py`.

**Spec:** `docs/superpowers/specs/2026-12-02-soft-online-design.md`, section 1c.

## Global Constraints

- Online is a setting, **off by default**. Turning it on says what is uploaded (team name, item history) and where.
- Account: a random secret made by the client on first join; no email or password. A "delete my online data" action.
- Server stores accounts, events and items: numbers and player-chosen names only. No game code or data.
- Network work never blocks the game thread. With no server, play is unchanged and events queue locally.
- The client reads the game only; nothing here changes guest memory, the save or the ledger's contents.
- Server: internet-facing with something to lose: TLS (reverse proxy in front), rate limits, size limits, backups.
- No new client dependency (system curl, WinHTTP). Server: standard library only, with a `docs/LICENSING.md` row.
- No upload from scripted runs, replays, bug dumps or read-only saves (test override: `EOS_ONLINE_LIVE=1`).
- The account secret never appears in a command line, a log, a bug report or a recording.
- No address of the owner's server in the repository: `online.server` is empty until the player sets it.
- Not in this plan: deploying to the owner's machine, team snapshots, invasions, auction house, cheat checks.

## Interfaces fixed here

API v1 (JSON; errors are `{"error": "<word>"}` with 400, 401, 404, 413, 429):

| Request | Body | Answer |
|---|---|---|
| `GET /v1/health` | | `{"ok":true,"api":1}` |
| `POST /v1/join` | `{"secret":"<64 hex>","name":"<1-20 printable>"}` | `{"account":"<32 hex>"}`; the same secret gets the same account |
| `POST /v1/records` (`Authorization: Bearer <secret>`) | `{"events":[{"id","type","detail","dungeon","floor","run","time"}],"items":[{"id","kind","event","state"}]}` | `{"refused":[{"id","why"}]}`; `why` is `taken`, `changed`, `unknown_event` or `bad` |
| `DELETE /v1/account` (Bearer) | | `{"deleted":true}` |

Limits: body 1 MiB; 2000 records per request; id 32 hex; type `[a-z_]{1,32}`; detail 120; run empty or 32 hex; kind
1-1399; state one of `held used lost sold given lost_track`; 200000 items per account; per address 60 requests a minute
and 5 joins an hour. History is append-only: a state change adds a row, nothing is rewritten.

## Review Focus

- Server unreachable, slow or answering rubbish (HTML, truncated JSON, 500): play continues, nothing counted as sent.
- A ledger of 10,000 items on first join: sent in batches within the limits, resumes after a restart half-way.
- Loading an older save: items the server saw as `used` are `held` again; accepted as a new history row, not refused.
- Two saves (two files) using one account, or one save copied: no crash, no endless resend of refused records.
- Quitting while a request is in flight: the program exits promptly and the ack file stays whole.

---

### Task 1: Server

**Files:** Create `server/skypc_online.py`, `server/test_server.py`, `server/Dockerfile`, `server/README.md`;
modify `tests/CMakeLists.txt` (ctest `online_server`), `docs/LICENSING.md` (Python, PSF license, server runtime).

**Interfaces:** Produces the API above; `python3 server/skypc_online.py serve --db PATH --port N [--bind 127.0.0.1]
[--trust-forwarded]` printing `listening on <port>` (port 0 picks one); `... backup DB DEST` (SQLite backup API).
The database stores only a SHA-256 of each secret.

- [ ] **Step 1: Failing tests** in `server/test_server.py` (unittest, starts the real service on port 0, temp db):
  `test_health`; `test_join_is_stable_per_secret`; `test_records_need_account` (401); `test_records_stored`;
  `test_state_change_appends_history` (two rows, none rewritten, `held`->`used`->`held` accepted);
  `test_other_account_cannot_take_an_id` (`refused` = `taken`, first owner unchanged); `test_kind_cannot_change`
  (`changed`); `test_item_without_event` (`unknown_event`); `test_hostile_input` (bad hex, kind 0 and 1400, 2001
  records, 2 MiB body, non-JSON, wrong types: 400/413, service still answers health); `test_join_rate_limit` (6th: 429);
  `test_delete_removes_everything`; `test_secret_not_stored`; `test_backup_restores`.
- [ ] **Step 2:** `./dev port build && ./dev port test -R online_server` fails (no module).
- [ ] **Step 3:** Implement. `ThreadingHTTPServer`, one SQLite connection per request, WAL, a socket timeout of 10 s,
  `Content-Length` checked before reading. Tables `accounts`, `events`, `items`, `history`. The README gives the
  Dockerfile run line, the reverse proxy for TLS, the backup command and what is stored.
- [ ] **Step 4:** `./dev port test -R online_server` passes.
- [ ] **Step 5:** Commit `online: server`.

### Task 2: What to send

**Files:** Create `game/src/online_sync.{hpp,cpp}`, `tests/test_online_sync.cpp`; modify `tests/CMakeLists.txt`,
`game/CMakeLists.txt`.

**Interfaces:** Consumes `ledger::State`. Produces, in `namespace online`:
`struct Acked { std::string account; std::map<std::string, std::string> items; };` (the account that got them; id -> state
the server has, `"refused"` for refused ids);
`struct Batch { std::string json; std::map<std::string, std::string> items; };`
`std::optional<Batch> next_batch(const ledger::State&, const Acked&, size_t max_records = 2000, size_t max_bytes = 1u << 20);`
(events of the batch's items are always in the same batch);
`bool apply_answer(const std::string& body, const Batch&, Acked&);` (false and `Acked` untouched unless the body is the
documented answer); `bool load(const std::filesystem::path&, Acked&); bool save(const std::filesystem::path&, const Acked&);`
(format `skypc-online 1`, temporary file then rename); `std::string json_string(std::string_view)`.

- [ ] **Step 1: Failing tests:** `nothing_to_send`; `new_items_with_their_events`; `only_changed_states`;
  `batches_respect_both_limits` (10000 items: every batch within limits, all sent once); `older_save_resends_state`;
  `rubbish_answer_acks_nothing` (empty, HTML, truncated, `{"error":"x"}`); `refused_not_resent`;
  `strings_are_escaped` (quote, backslash, control byte, non-ASCII game byte); `ack_file_round_trip`;
  `damaged_ack_file_means_nothing_acked`; `other_account_means_nothing_acked` (`void for_account(Acked&, const std::string&)`
empties it when the account differs: a second save after "delete my online data" is sent again).
- [ ] **Step 2:** `./dev port test -R online_sync` fails to compile.
- [ ] **Step 3:** Implement. No platform code in this unit.
- [ ] **Step 4:** Passes. - [ ] **Step 5:** Commit `online: what to send`.

### Task 3: HTTP helper

**Files:** Create `game/src/http.{hpp,cpp}`, `tests/test_http.py`, `tests/test_http.cpp` (a tiny command-line driver);
modify `game/src/update_check.cpp` (use it; behaviour unchanged), both `CMakeLists.txt`.

**Interfaces:** `namespace http { struct Response { int status; std::string body; }; struct Request { std::string method,
url, agent, bearer, body; std::filesystem::path scratch; size_t max_body = 1u << 20; };
std::optional<Response> send(const Request&, const std::atomic<bool>* cancel = nullptr); bool allowed(const std::string& url); }`
`allowed`: https anywhere; http only for `127.0.0.1`, `localhost`, `[::1]`.

- [ ] **Step 1: Failing test** (ctest `http`, against a local Python server): methods, status 200/401/500 returned,
  body and bearer arrive; the secret is not in any process's command line while a 2 s request runs (read
  `/proc/*/cmdline`); a body over `max_body` and a closed port give no response; cancel ends a hanging request within 1 s;
  `allowed` cases including `http://127.0.0.1.example.org`.
- [ ] **Step 2:** fails. - [ ] **Step 3:** Implement: curl with headers and body from files created 0600 in `scratch`
  and removed afterwards, no redirects followed; WinHTTP on Windows, redirects disabled.
- [ ] **Step 4:** `./dev port test -R "http|release"` passes, and the Windows cross build of HANDOFF.md still compiles.
- [ ] **Step 5:** Commit `online: HTTP helper`.

### Task 4: Client service

**Files:** Create `game/src/online.{hpp,cpp}`; modify `game/src/ledger.hpp`, `game/src/ledger_hooks.cpp`,
`game/src/settings.{hpp,cpp}`, `game/src/main.cpp`, `tools/scenario_test.py`, `tests/test_settings.cpp`;
create `tests/scenarios/online_upload.txt`, `online_off.txt`, `online_down.txt`.

**Interfaces:** Consumes Tasks 2 and 3. Produces: `void ledger::on_commit(std::function<void(const State&)>)` (called
after each commit, including the first look's); `namespace online { struct Config { bool enabled; std::string server,
team_name; std::filesystem::path data_dir, save_path; }; void configure(const Config&); void committed(ledger::State);
std::string status(); void delete_data(); void shutdown(); }`. Settings `online.enabled` (false), `online.server` ("").
Account secret: `<data dir>/online-account.txt` (0600), made on first join. Acked: `<save>.online`. Team name: guest
`0x022AC258`, 10 bytes, converted like the achievements code; empty: `Team`.
Scenario directives: `server [refuse|rubbish|down]` (a fake server in the runner, its URL put into the settings, every
request written to `server.log`), `expect_server REGEX`, `forbid_server REGEX`.

- [ ] **Step 1: Failing scenarios.** `online_upload` (steps of `ledger_save_reload`, `online.enabled=true`,
  `EOS_ONLINE_LIVE=1`): `expect_server ^POST /v1/join`, `expect_server ^POST /v1/records items=4`, log
  `^online: sent 4, 0 left`, the second run (`again`) sends nothing. `online_off` (same, default settings):
  `forbid_server .` Also without `EOS_ONLINE_LIVE`: nothing. `online_down` (`server down`): same ledger expectations as
  `ledger_save_reload`, picture identical to it, log `^online: server not reachable`. Settings test for both keys.
- [ ] **Step 2:** the three scenarios and `settings` fail.
- [ ] **Step 3:** Implement: one thread, woken by `committed` and settings changes; join, then batches until nothing is
  left; on failure wait 30 s doubling to 15 min; 401 means join again once. `shutdown` cancels the request in flight.
  Bug reports and recordings list their files explicitly: add neither the secret nor `.online`.
- [ ] **Step 4:** `./dev port test -R "online|ledger|settings"` passes.
- [ ] **Step 5:** Commit `online: account and upload`.

### Task 5: The Online tab, deletion, docs

**Files:** Modify `game/src/ui/settings_window.cpp`; create `tests/eos_online_ui.txt`,
`tests/scenarios/online_ui.txt`; docs `FEATURES.md`, `HANDOFF.md`, `EOS_STATUS.md`, `USER_CHECKS.md`.

**Interfaces:** Consumes `online::status()`, `online::delete_data()`.

- [ ] **Step 1: Failing UI scenario:** the F1 window has a tab "Online" with: toggle "Online features" (off), server
  address field, this text: "When on, your team name and the history of your items (which items you got, where, and what
  happened to them) are sent to the server above. No save file or game data is sent.", a status line, and "Delete my
  online data" behind a confirm window. Turning on with an empty or disallowed address shows "Enter a server address
  (https)". After confirming deletion: `expect_server ^DELETE /v1/account`, online is off, secret and `.online` removed;
  when the server is unreachable they are kept and the status says the data was not deleted.
- [ ] **Step 2:** fails. - [ ] **Step 3:** Implement with the window's existing row and modal controls.
- [ ] **Step 4:** `./dev port test -R online` passes; look at every new picture. Then the full suite.
- [ ] **Step 5:** Docs per the skypc-port finish protocol; `python3 tools/check_no_game_data.py`; commit `online: Online tab`.
