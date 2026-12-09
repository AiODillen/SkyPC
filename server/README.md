# SkyPC online service

Accounts, item histories, shared teams, invasions and bounties for SkyPC's online features. One Python file, standard library only, SQLite database.

## Run

    docker build -t skypc-online server/
    docker run -d --name skypc-online --restart unless-stopped -p 127.0.0.1:8080:8080 -v skypc-online:/data skypc-online

The service speaks plain HTTP. Put a reverse proxy with a certificate in front of it and publish only the proxy. With
Caddy:

    online.example.org {
        reverse_proxy 127.0.0.1:8080
    }

The image runs with `--trust-forwarded`: rate limits count the last `X-Forwarded-For` entry, which the proxy adds. Never
expose that port directly, or a client can pick its own address. Let the proxy limit open connections too: the service
limits requests, not connections.

Without Docker: `python3 server/skypc_online.py serve --db online.sqlite --port 8080`.

## Co-op relay

A second, separate service for co-op: room codes, and a UDP relay for players who cannot connect directly. It stores
nothing on disk and does not look into what it forwards. The game does not use it yet (netplay is not built).
Protocol: `docs/superpowers/specs/2026-12-09-coop-relay.md`.

    docker build -t skypc-relay -f server/Dockerfile.relay server/
    docker run -d --name skypc-relay --restart unless-stopped -p 24872:24872/udp skypc-relay

It is plain UDP: no reverse proxy. Publish the port with the host's own address visible to the container (a proxy that
rewrites source addresses breaks the per-address limits and the addresses players learn of each other). Without Docker:
`python3 server/skypc_relay.py serve --bind 0.0.0.0 --port 24872`.

## Backup

    docker exec skypc-online python3 /app/skypc_online.py backup /data/online.sqlite /data/backup.sqlite
    docker cp skypc-online:/data/backup.sqlite .

To restore, stop the service and put the copy in place of `online.sqlite` (remove `online.sqlite-wal` and `-shm`).

## What is stored

- Per account: a random ID, the SHA-256 of the client's secret, the team name, the time it joined.
- Per item: its random ID, item kind number, state, and every state change with the time it arrived.
- Per event: its random ID, type, a short detail text, dungeon and floor numbers, run ID, the time the client gave.

- Per shared team: its team string (species, names, levels, stats, moves, held item numbers) and strength score.
- Per invasion or bounty: its random token, who asked and whose team it was, the result and the reward's item number.

No save files, no game data, no e-mail addresses, passwords or stored network addresses (the log lines on stderr do name
the address of each request). `DELETE /v1/account` removes an account with all its items, events and team.

## Limits

Request body 1 MiB, 2000 records per request, 200000 items and 600000 item state changes per account
(`--max-items`, `--max-history`). Per address: 60 requests a minute, 5 joins an hour, 500000 records a day
(`--daily-records`); an IPv6 /64 counts as one address. Above 2048 MiB of data (`--max-db-mb`) nothing more is stored
(`503 server_full`); accounts and teams can still be deleted. A team or a question counts as one daily record.
An account has at most 20 invasions without a result, each for 7 days, and 40 bounties, each for 30; decided ones are
forgotten after 30.
`--invasion-chance` (default 15) is the percent per floor told to clients. The counts are forgotten when the service restarts.

## API

| Request | Body | Answer |
|---|---|---|
| `GET /v1/health` | | `{"ok":true,"api":1}` |
| `POST /v1/join` | `{"secret": 64 hex, "name": 1-20 characters}` | `{"account": 32 hex}` |
| `POST /v1/records` (`Authorization: Bearer <secret>`) | `{"events": [...], "items": [...]}` | `{"refused": [{"id", "why"}]}` |
| `DELETE /v1/account` (Bearer) | | `{"deleted": true}` |
| `PUT /v1/team` (Bearer) | `{"team": team string}` | `{"score": n}` |
| `DELETE /v1/team` (Bearer) | | `{"deleted": true}` |
| `POST /v1/candidates` (Bearer) | `{"team": the asker's}` | `{"chance": 0-100, "candidates": "<token> <reward item> <team>\n..."}` |
| `POST /v1/bounties` (Bearer) | `{"team": the asker's, "count": 1-3 (left out: 3)}` | `{"bounties": "<token> <bonus item or 0> <team>\n..."}`, the item only for a stronger team |
| `POST /v1/results` (Bearer) | `{"token", "result": "won" or "lost"}` | `{"reward": item number or 0}` |
| `POST /v1/news` (Bearer) | `{}` | `{"news": "<won or lost> <asker name hex>[ bounty]\n..."}` |

A result is reported once: the first `won` or `lost` for a token stands (a different second one is answered 400 `changed`, and the owner's news holds the first only). A lost challenge is final, as a lost wanted team is (owner, 2026-12-09).
Results are reported by the player who was invaded; news tells the team's owner once. The client asks for
candidates once per dungeon run and rolls the chance itself, once per floor.

The team string is described in `docs/superpowers/plans/2026-12-03-team-snapshots-and-invasions.md`.

Errors are `{"error": word}` with status 400, 401, 404, 413, 429, 500 or 503.
