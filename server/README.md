# SkyPC online service

Accounts and item histories for SkyPC's online features. One Python file, standard library only, SQLite database.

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

## Backup

    docker exec skypc-online python3 /app/skypc_online.py backup /data/online.sqlite /data/backup.sqlite
    docker cp skypc-online:/data/backup.sqlite .

To restore, stop the service and put the copy in place of `online.sqlite` (remove `online.sqlite-wal` and `-shm`).

## What is stored

- Per account: a random ID, the SHA-256 of the client's secret, the team name, the time it joined.
- Per item: its random ID, item kind number, state, and every state change with the time it arrived.
- Per event: its random ID, type, a short detail text, dungeon and floor numbers, run ID, the time the client gave.

No save files, no game data, no e-mail addresses, passwords or stored network addresses (the log lines on stderr do name
the address of each request). `DELETE /v1/account` removes an account with all its items and events.

## Limits

Request body 1 MiB, 2000 records per request, 200000 items and 600000 item state changes per account
(`--max-items`, `--max-history`). Per address: 60 requests a minute, 5 joins an hour, 500000 records a day
(`--daily-records`); an IPv6 /64 counts as one address. Above 2048 MiB of data (`--max-db-mb`) nothing more is stored
(`503 server_full`); accounts can still be deleted. The counts are forgotten when the service restarts.

## API

| Request | Body | Answer |
|---|---|---|
| `GET /v1/health` | | `{"ok":true,"api":1}` |
| `POST /v1/join` | `{"secret": 64 hex, "name": 1-20 characters}` | `{"account": 32 hex}` |
| `POST /v1/records` (`Authorization: Bearer <secret>`) | `{"events": [...], "items": [...]}` | `{"refused": [{"id", "why"}]}` |
| `DELETE /v1/account` (Bearer) | | `{"deleted": true}` |

Errors are `{"error": word}` with status 400, 401, 404, 413, 429, 500 or 503.
