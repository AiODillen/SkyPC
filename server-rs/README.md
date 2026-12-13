# skypc-server

The SkyPC online server: HTTP API (registration, friends, presence, party finder, reports) and a UDP relay for
co-op rooms, in one static Rust binary with a SQLite file store. Operator guide: `docs/RUNBOOK.md`. Protocol:
`docs/superpowers/specs/online-wire.md`. Licence: GPL-3.0-or-later (repository `LICENSE`); third-party notices in
`deploy/THIRD-PARTY.txt`.

## Build and test

From the workspace root (`./dev` runs everything in the dev container with the pinned toolchain, `rust-toolchain.toml`):

```sh
./dev server build --release          # target/release/skypc-server
./dev server test                     # unit, integration and abuse tests
./dev server clippy                   # -D warnings
./dev server deny                     # licences, advisories, sources
./dev server audit                    # RustSec advisories
./dev server load                     # ignored load runs, release build, one at a time
```

Without `./dev`: `cargo build --release --locked` in this directory with the Rust version of `rust-toolchain.toml`.

## Run

```sh
cp deploy/config.toml /tmp/skypc.toml     # edit store_path and audience
target/release/skypc-server --config /tmp/skypc.toml
curl http://127.0.0.1:8080/healthz        # ok
target/release/skypc-server --config /tmp/skypc.toml admin show Name#1234    # moderation CLI
```

## Image

```sh
podman build -t skypc-server --build-context repo=.. -f Containerfile .    # from this directory
./dev server image-test                                                   # build, start read-only, check, SIGTERM
```

`FROM scratch`, static musl binary, user 65532, one volume `/data`, about 7 MB. `deploy/` holds the systemd unit, example
configs (every key), nginx and Caddy snippets, nftables rules and sysctl notes.
