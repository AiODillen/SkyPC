//! Server configuration: every limit is a named field with a default; TOML loadable.
use serde::Deserialize;

/// Error loading a config file.
#[derive(Debug)]
pub struct ConfigError(pub String);

impl std::fmt::Display for ConfigError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "config: {}", self.0)
    }
}

impl std::error::Error for ConfigError {}

/// All tunable limits and switches. Unknown TOML keys are rejected.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(default, deny_unknown_fields)]
pub struct Config {
    /// Max friends per key.
    pub max_friends: u32,
    /// Max pending friend requests sent per key.
    pub max_requests_sent: u32,
    /// Max pending friend requests received per key.
    pub max_requests_received: u32,
    /// Max blocked keys per key.
    pub max_blocks: u32,
    /// Open friend requests older than this are dropped by the sweep, days.
    pub friend_request_ttl_days: u32,
    /// Friend requests: per-key bucket refill, requests per minute (checked first).
    pub friend_req_key_per_min: u32,
    /// Friend requests: per-key bucket size.
    pub friend_req_key_burst: u32,
    /// Friend requests: per-address bucket refill, requests per minute (loose: CGNAT is shared).
    pub friend_req_addr_per_min: u32,
    /// Friend requests: per-address bucket size.
    pub friend_req_addr_burst: u32,
    /// A declined, removed or blocked request: the same sender cannot ask that target again for this many days.
    pub friend_cooldown_days: u32,
    /// Friend requests one key may receive per UTC day (so an inbox cannot be kept full).
    pub friend_requests_per_target_per_day: u32,
    /// Other friend writes (accept, remove, block, unblock, clear): per-key bucket refill, per minute.
    pub friend_write_per_min: u32,
    /// Friend writes: per-key bucket size.
    pub friend_write_burst: u32,
    /// Friend reads (list, requests): per-key bucket refill, per minute.
    pub friend_read_per_min: u32,
    /// Friend reads: per-key bucket size.
    pub friend_read_burst: u32,
    /// Presence entry lifetime, seconds.
    pub presence_ttl_s: u64,
    /// Presence updates: per-key bucket refill, per minute (12 = one per 5 s).
    pub presence_key_per_min: u32,
    /// Presence updates: per-key burst.
    pub presence_key_burst: u32,
    /// Most keys in the presence table; a new key past it gets `503` until the sweep frees room.
    pub presence_max_entries: usize,
    /// Longest `wait` of `GET /v1/events`, seconds (the request is clamped to 1..=this).
    pub events_wait_max_s: u64,
    /// Long-polls held at once, all keys together; more get `503`. Each one holds an HTTP
    /// connection, so it must stay below `http_max_connections`.
    pub events_waiters_max: usize,
    /// Queued events per key; the oldest is dropped past it.
    pub events_queue_cap: usize,
    /// Queued events older than this are dropped, seconds.
    pub events_ttl_s: u64,
    /// Most keys with queued events or waiting polls; events for other keys are dropped.
    pub events_max_keys: usize,
    /// Most events queued in all, over every key; past it the pushing target's oldest goes first.
    pub events_total_max: usize,
    /// Long-polls one address (IPv6 by /64) may hold at once.
    pub events_waiters_per_addr: usize,
    /// Share of `events_waiters_max`, percent, kept for keys older than `new_key_wait_s`.
    pub events_reserved_aged_pct: u32,
    /// A key announces "came online" to its friends at most once per this many seconds.
    pub presence_announce_cooldown_s: u64,
    /// `GET /v1/events`: per-key bucket refill, per minute.
    pub events_key_per_min: u32,
    /// `GET /v1/events`: per-key burst.
    pub events_key_burst: u32,
    /// Public listing lifetime, seconds.
    pub listing_ttl_s: u64,
    /// Lowest client build number the finder serves; older builds get `426` (0: any build).
    pub min_build: u32,
    /// Listing publishes: per-key bucket refill, per minute.
    pub finder_create_per_min: u32,
    /// Listing publishes: per-key bucket size.
    pub finder_create_burst: u32,
    /// Other finder writes (heartbeat, delete, join, answer, rooms, invitations): per-key refill, per minute.
    pub finder_write_per_min: u32,
    /// Finder writes: per-key bucket size.
    pub finder_write_burst: u32,
    /// `GET /v1/listings`: per-key bucket refill, per minute.
    pub finder_read_per_min: u32,
    /// `GET /v1/listings`: per-key bucket size.
    pub finder_read_burst: u32,
    /// Every finder route: per-address bucket refill, per minute (loose: CGNAT is shared; checked after the key's).
    pub finder_addr_per_min: u32,
    /// Finder routes: per-address bucket size.
    pub finder_addr_burst: u32,
    /// Most listings held in all; a new one past it gets `503`.
    pub listings_max: usize,
    /// Pending join requests one listing holds at once (must stay below `events_queue_cap`).
    pub finder_pending_per_listing: usize,
    /// Extra pending joins a listing takes from friends of the host once strangers filled
    /// `finder_pending_per_listing` (`finder_pending_per_listing` + this must stay below `events_queue_cap`).
    pub finder_pending_friends_reserved: usize,
    /// Pending joins from one address (IPv6 by /48) a listing takes from strangers.
    pub finder_pending_per_addr48: usize,
    /// Rooms per client address bucket of IPv6 /48 (the /64 cap is `relay_rooms_per_addr`).
    pub relay_rooms_per_addr48: u32,
    /// Rooms a key younger than `new_key_wait_s` may hold (friends-only listings and invitations only).
    pub rooms_per_new_key: u32,
    /// Share of `listings_max` and `rooms_max`, percent, kept for keys older than `new_key_wait_s`.
    pub finder_reserved_aged_pct: u32,
    /// Known ROM dumps, `<region>-<SHA-1 of the .nds>`; a listing's `rom` must be one of them (empty: any well-formed).
    pub known_roms: Vec<String>,
    /// Pending join requests one key holds at once, over all listings.
    pub finder_joins_per_key: usize,
    /// Pending join requests held in all.
    pub finder_pending_max: usize,
    /// A join request the host has not answered lapses after this many seconds.
    pub join_ttl_s: u64,
    /// A relay ticket not redeemed lapses after this many seconds.
    pub ticket_ttl_s: u64,
    /// A room invitation not accepted lapses after this many seconds.
    pub invite_ttl_s: u64,
    /// Most rooms held in all; a new one past it gets `503`.
    pub rooms_max: usize,
    /// A room nobody touches (redeems a ticket or relays) for this long is dropped, seconds.
    pub room_ttl_s: u64,
    /// Wait before a new key may send friend requests or list publicly, seconds.
    pub new_key_wait_s: u64,
    /// Relay replay window (packets).
    pub relay_replay_window: u32,
    /// Relay sustained rate per room, bytes per second.
    pub relay_room_bytes_per_s: u32,
    /// Relay one-time reserve per room after the host announces a transfer, bytes (a save).
    pub relay_room_burst_bytes: u32,
    /// Relay per-room bucket size, bytes (ordinary jitter; the reserve is separate).
    pub relay_room_bucket_bytes: u32,
    /// Least time between two transfer announces of a room, seconds.
    pub relay_transfer_interval_s: u64,
    /// Relay packets per second per connection (checked first, junk counts too).
    pub relay_conn_pkts_per_s: u32,
    /// Relay packet bucket per connection.
    pub relay_conn_pkts_burst: u32,
    /// Relay ingress bytes per second per connection.
    pub relay_conn_bytes_per_s: u32,
    /// Relay ingress byte bucket per connection (holds a save).
    pub relay_conn_bytes_burst: u32,
    /// Share of the room's sustained budget one member may use while the others are active, percent.
    pub relay_member_share_pct: u32,
    /// Players per room.
    pub relay_players_per_room: u32,
    /// Rooms per key.
    pub relay_rooms_per_key: u32,
    /// Rooms per client address.
    pub relay_rooms_per_addr: u32,
    /// Idle room member dropped after, seconds.
    pub relay_idle_s: u64,
    /// Start the UDP relay (off by default; the API runs without it).
    pub relay_enabled: bool,
    /// UDP address the relay binds (published directly, not through the reverse proxy).
    pub relay_bind: String,
    /// Relay HELLO answers: global bucket refill, per second, after the per-source limits.
    pub relay_hello_per_s: u32,
    /// Relay HELLO answers: global bucket size.
    pub relay_hello_burst: u32,
    /// Relay HELLOs answered per second per source (IPv6 /64, IPv4 address); a fixed-size sketch.
    pub relay_hello_per_src_per_s: u32,
    /// Relay HELLOs answered per second per IPv6 /48 (IPv4 /24).
    pub relay_hello_per_48_per_s: u32,
    /// Relay HELLOs answered per second per IPv6 /32 (IPv4 /16).
    pub relay_hello_per_32_per_s: u32,
    /// Relay JOIN/REBIND (signature or MAC check) per second per proven source (IPv6 /64, IPv4 address).
    pub relay_join_per_src_per_s: u32,
    /// Relay JOIN/REBIND per second per IPv6 /48 (IPv4 /24).
    pub relay_join_per_48_per_s: u32,
    /// Relay JOIN/REBIND per second per IPv6 /32 (IPv4 /16): about 20 % of the global cap.
    pub relay_join_per_32_per_s: u32,
    /// Relay JOIN/REBIND: global bucket refill, per second (guards the CPU).
    pub relay_join_global_per_s: u32,
    /// Relay JOIN/REBIND: global bucket size.
    pub relay_join_global_burst: u32,
    /// Socket receive and send buffer of the relay, bytes (capped by the kernel's rmem_max/wmem_max).
    pub relay_socket_buffer_bytes: usize,
    /// The relay logs its counters this often, seconds.
    pub relay_log_every_s: u64,
    /// Relay egress, all rooms together, bytes per second (also the bucket size). The default,
    /// 64 MiB/s, is about 537 Mbit/s (512 Mibit/s): lower it to the host's uplink.
    pub relay_egress_bytes_per_s: u32,
    /// Datagrams queued between the relay's socket reader and its worker; more are shed.
    pub relay_queue_len: usize,
    /// Relay resume credentials live this long after they were last refreshed, seconds (the relay
    /// refreshes a connected member's credential every half of it).
    pub resume_credential_ttl_s: u64,
    /// File holding the 32-byte resume secret (created 0600 on first start). `None`:
    /// `resume.key` next to `store_path` ([`Config::resume_secret_file`]). If it cannot be used the
    /// server logs a warning and takes a random secret per process (rooms then do not survive a
    /// restart).
    pub resume_secret_path: Option<std::path::PathBuf>,
    /// Host RESUMEs waiting for their block lookup at once; more are refused.
    pub resume_jobs_max: usize,
    /// A host RESUME's block lookup gets this long, milliseconds; then it is refused.
    pub resume_lookup_timeout_ms: u64,
    /// SIGTERM/SIGINT drain: in-flight HTTP requests and the relay get at most this long, seconds.
    pub drain_s: u64,
    /// TCP address the HTTP API binds (plain HTTP behind the reverse proxy).
    pub http_bind: String,
    /// The SQLite store file.
    pub store_path: std::path::PathBuf,
    /// Time a client has to send a request's headers, seconds (slow-request protection).
    pub http_header_timeout_s: u64,
    /// Time to answer one request, seconds; `GET /v1/events` instead gets `events_wait_max_s` + 10.
    pub http_request_timeout_s: u64,
    /// HTTP connections held at once; more are closed at accept.
    pub http_max_connections: usize,
    /// Listen backlog of the API socket (connections the kernel queues before accept); the
    /// kernel caps it at `net.core.somaxconn`. 1 to 65535.
    pub http_listen_backlog: u32,
    /// Allowed clock skew on signed requests, seconds.
    pub clock_skew_s: u64,
    /// Request body limit, bytes.
    pub body_limit_bytes: usize,
    /// Lowest tag number.
    pub tag_min: u32,
    /// Highest tag number.
    pub tag_max: u32,
    /// Max owners per display name.
    pub max_owners_per_name: u32,
    /// Freed tag numbers stay quarantined, days.
    pub tag_quarantine_days: u32,
    /// New owners (registrations) one name skeleton may get per hour; more get a generic `429`
    /// (so the numbers of a popular name cannot be squatted in minutes).
    pub name_new_owners_per_hour: u32,
    /// An account that never made a signed request after registering is deleted this many
    /// days after it was made (its number is free again at once, no quarantine).
    pub unused_account_ttl_days: u32,
    /// Registered keys at most (the in-memory key cache's bound); past it registration answers a
    /// generic `503`.
    pub keys_max: usize,
    /// Rename allowed once per this many days.
    pub rename_interval_days: u32,
    /// Report retention, days.
    pub report_retention_days: u32,
    /// `POST /v1/reports`: per-key bucket refill, reports per minute.
    pub report_per_min: u32,
    /// `POST /v1/reports`: per-key burst.
    pub report_burst: u32,
    /// Report calls a key aged 3 days or more may make per UTC day (stored or not).
    pub report_daily_cap: u32,
    /// Report calls a key younger than 3 days may make per UTC day (stored or not).
    pub report_daily_cap_young: u32,
    /// Automatic mutes one established reporter key (age 3 days or more) may feed per 24 hours.
    pub report_mutes_per_reporter_per_day: u32,
    /// Reports kept at most (a table bound; the oldest go first).
    pub reports_max_rows: u32,
    /// Auto-action window, hours: only reports this recent count.
    pub report_window_hours: u32,
    /// Weighted reports inside the window (reporter key age: 0 below the new-key wait, 1 to 3
    /// days, 2 from 3 days) that mark a key "needs review"; only weight-2 reports count toward
    /// the automatic mute that hides the key from public listings (6 = three established keys).
    pub report_mute_threshold: u32,
    /// How long an automatic mute lasts, hours.
    pub report_mute_hours: u32,
    /// Automatic mutes per 24 hours, all keys together.
    pub report_auto_mute_max_per_day: u32,
    /// Audit rows kept at most (`admin_actions`; the oldest go first).
    pub admin_actions_max: u32,
    /// Audit rows older than this many days are swept.
    pub admin_actions_retention_days: u32,
    /// The only operator identity written to the audit table (a label, not a person).
    pub admin_label: String,
    /// Audience bound into every signed request: the public host name clients sign for.
    pub audience: String,
    /// Signed requests: per-address bucket refill, requests per second (loose: CGNAT is shared).
    pub auth_addr_per_s: u32,
    /// Signed requests: per-address bucket size.
    pub auth_addr_burst: u32,
    /// Signed requests: per-key bucket refill, requests per second.
    pub auth_key_per_s: u32,
    /// Signed requests: per-key bucket size.
    pub auth_key_burst: u32,
    /// Signed requests: per-/48 bucket refill for IPv6 (a coarser second level, so cycling
    /// through the 65536 /64s of one /48 does not multiply the per-address allowance).
    pub auth_addr48_per_s: u32,
    /// Signed requests: per-/48 bucket size.
    pub auth_addr48_burst: u32,
    /// Signed requests: global bucket refill, verifications per second (guards the CPU).
    pub auth_global_per_s: u32,
    /// Signed requests: global bucket size.
    pub auth_global_burst: u32,
    /// Signed requests: unproven attempts allowed per second per source /64 (IPv4: /32). Every
    /// request that passes the header and size checks is charged when it starts and refunded
    /// only when it is accepted (signature, ban, per-key bucket and nonce all pass), so
    /// failures, banned keys, replays, aborted or stalled bodies and requests in flight count. A source past it is refused before the global bucket; nothing is charged
    /// to the key a request names.
    pub auth_fail_per_src_per_s: u32,
    /// Signed requests: unproven attempts per second per IPv6 /48 (IPv4: /24); enforced only
    /// while the global verify bucket is below half full.
    pub auth_fail_per_48_per_s: u32,
    /// Signed requests: unproven attempts per second per IPv6 /32 (IPv4: /16); enforced only
    /// while the global verify bucket is below half full.
    pub auth_fail_per_32_per_s: u32,
    /// Signed requests: the per-source allowance instead of `auth_fail_per_src_per_s` for a
    /// loopback or private peer when no `trusted_client_header` is set (a reverse proxy or NAT
    /// in front: every client shares that address).
    pub auth_fail_shared_per_s: u32,
    /// Also treat CGNAT peers (100.64.0.0/10, e.g. Tailscale) as shared for
    /// `auth_fail_shared_per_s` (default: loopback and RFC 1918 only, plus IPv6 loopback and
    /// unique-local).
    pub auth_shared_include_cgnat: bool,
    /// Registration (`register`): global bucket refill, registrations per second.
    pub auth_register_per_s: u32,
    /// Registration: global bucket size.
    pub auth_register_burst: u32,
    /// Registration: per-address (IPv6: per /48, one site) bucket refill, applied before the
    /// global registration bucket so one address cannot drain it.
    pub auth_register_addr_per_s: u32,
    /// Registration: per-address bucket size.
    pub auth_register_addr_burst: u32,
    /// Registration: per IPv4 /24 (IPv6 /48) per second, checked after the proof of work and
    /// before the global registration bucket.
    pub auth_register_per_24_per_s: u32,
    /// Registration: per IPv4 /16 (IPv6 /32) per second, as `auth_register_per_24_per_s`.
    pub auth_register_per_16_per_s: u32,
    /// Registration proof of work: leading zero bits required at normal load (1 to 32).
    pub pow_base_difficulty: u32,
    /// Registration proof of work: the most bits ever required (`pow_base_difficulty` to 32).
    pub pow_max_difficulty: u32,
    /// Registrations per minute above which the difficulty rises (one bit per doubling).
    pub pow_rate_threshold_per_min: u32,
    /// Lifetime of a registration challenge, seconds.
    pub pow_challenge_ttl_s: u64,
    /// Name deny list: a file with one lowercase word per line, loaded at startup; a name whose
    /// look-alike skeleton contains a word is refused. Off (None) by default.
    pub name_denylist: Option<std::path::PathBuf>,
    /// Share of the nonce memory (percent, 1 to 100) that keys never seen before (the
    /// `register` path) may hold together.
    pub auth_new_key_nonce_share_pct: u32,
    /// Header carrying the real client address behind a reverse proxy; off (None) by default.
    pub trusted_client_header: Option<String>,
    /// Only trust that header when the peer is this proxy; off (None) by default.
    pub trusted_proxy_source: Option<String>,
    /// Start without `trusted_client_header` (the server is reached directly, or every client
    /// may share one address: 8 long-polls, 4 rooms and 50 signed requests per second for the
    /// whole service). Without this or the header the server refuses to start.
    pub allow_shared_client_address: bool,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            max_friends: 200,
            max_requests_sent: 50,
            max_requests_received: 50,
            max_blocks: 500,
            friend_request_ttl_days: 30,
            friend_req_key_per_min: 10,
            friend_req_key_burst: 10,
            friend_req_addr_per_min: 120,
            friend_req_addr_burst: 60,
            friend_cooldown_days: 30,
            friend_requests_per_target_per_day: 20,
            friend_write_per_min: 30,
            friend_write_burst: 10,
            friend_read_per_min: 60,
            friend_read_burst: 20,
            presence_ttl_s: 45,
            presence_key_per_min: 12,
            presence_key_burst: 3,
            presence_max_entries: 100_000,
            events_wait_max_s: 25,
            events_waiters_max: 12_000,
            events_queue_cap: 64,
            events_ttl_s: 300,
            events_max_keys: 20_000,
            events_total_max: 200_000,
            events_waiters_per_addr: 8,
            events_reserved_aged_pct: 20,
            presence_announce_cooldown_s: 30,
            events_key_per_min: 60,
            events_key_burst: 20,
            listing_ttl_s: 60,
            min_build: 0,
            finder_create_per_min: 6,
            finder_create_burst: 3,
            finder_write_per_min: 60,
            finder_write_burst: 20,
            finder_read_per_min: 30,
            finder_read_burst: 10,
            finder_addr_per_min: 600,
            finder_addr_burst: 200,
            listings_max: 20_000,
            finder_pending_per_listing: 16,
            finder_joins_per_key: 4,
            finder_pending_friends_reserved: 4,
            finder_pending_per_addr48: 4,
            relay_rooms_per_addr48: 8,
            rooms_per_new_key: 1,
            finder_reserved_aged_pct: 20,
            known_roms: vec![
                "eu-c838a5adf1ed32d2da8454976e5b1a1aa189c139".to_string(),
                "us-5fa96ca8d8dd6405d6cd2bad73ed68bc73a9d152".to_string(),
                "jp-7785138dd343b6f2d0f2c9cadc26b4aa927161d7".to_string(),
            ],
            finder_pending_max: 50_000,
            join_ttl_s: 30,
            ticket_ttl_s: 30,
            invite_ttl_s: 30,
            rooms_max: 5000,
            room_ttl_s: 120,
            new_key_wait_s: 30 * 60,
            relay_replay_window: 1024,
            relay_room_bytes_per_s: 32 * 1024,
            relay_room_burst_bytes: 512 * 1024,
            relay_room_bucket_bytes: 64 * 1024,
            relay_transfer_interval_s: 30,
            relay_conn_pkts_per_s: 200,
            relay_conn_pkts_burst: 400,
            relay_conn_bytes_per_s: 64 * 1024,
            relay_conn_bytes_burst: 1024 * 1024,
            relay_member_share_pct: 60,
            relay_players_per_room: 4,
            relay_rooms_per_key: 2,
            relay_rooms_per_addr: 4,
            relay_idle_s: 30,
            relay_enabled: false,
            relay_bind: "0.0.0.0:7777".to_string(),
            relay_hello_per_s: 100_000,
            relay_hello_burst: 100_000,
            relay_hello_per_src_per_s: 20,
            relay_hello_per_48_per_s: 400,
            relay_hello_per_32_per_s: 4000,
            relay_join_per_src_per_s: 5,
            relay_join_per_48_per_s: 50,
            relay_join_per_32_per_s: 200,
            relay_join_global_per_s: 1000,
            relay_join_global_burst: 2000,
            relay_socket_buffer_bytes: 4 * 1024 * 1024,
            relay_log_every_s: 60,
            relay_egress_bytes_per_s: 64 * 1024 * 1024,
            relay_queue_len: 4096,
            resume_credential_ttl_s: 600,
            resume_secret_path: None,
            resume_jobs_max: 256,
            resume_lookup_timeout_ms: 5_000,
            drain_s: 20,
            http_bind: "127.0.0.1:8080".to_string(),
            store_path: std::path::PathBuf::from("skypc.db"),
            http_header_timeout_s: 10,
            http_request_timeout_s: 15,
            http_max_connections: 16_384,
            http_listen_backlog: 4096,
            clock_skew_s: 60,
            body_limit_bytes: 64 * 1024,
            tag_min: 1000,
            tag_max: 9999,
            max_owners_per_name: 9000,
            tag_quarantine_days: 60,
            rename_interval_days: 30,
            name_new_owners_per_hour: 60,
            unused_account_ttl_days: 14,
            keys_max: 2_000_000,
            report_retention_days: 30,
            report_per_min: 6,
            report_burst: 3,
            report_daily_cap: 20,
            report_daily_cap_young: 5,
            report_mutes_per_reporter_per_day: 3,
            reports_max_rows: 50_000,
            report_window_hours: 72,
            report_mute_threshold: 6,
            report_mute_hours: 24,
            report_auto_mute_max_per_day: 20,
            admin_actions_max: 5000,
            admin_actions_retention_days: 180,
            admin_label: "admin".to_string(),
            audience: "localhost".to_string(),
            auth_addr_per_s: 50,
            auth_addr_burst: 200,
            auth_key_per_s: 10,
            auth_key_burst: 40,
            auth_addr48_per_s: 200,
            auth_addr48_burst: 800,
            auth_global_per_s: 6000,
            auth_global_burst: 12_000,
            auth_fail_per_src_per_s: 5,
            auth_fail_per_48_per_s: 50,
            auth_fail_per_32_per_s: 300,
            auth_fail_shared_per_s: 200,
            auth_shared_include_cgnat: false,
            auth_register_per_s: 5,
            auth_register_burst: 20,
            auth_register_addr_per_s: 1,
            auth_register_addr_burst: 5,
            auth_register_per_24_per_s: 2,
            auth_register_per_16_per_s: 4,
            pow_base_difficulty: 16,
            pow_max_difficulty: 28,
            pow_rate_threshold_per_min: 60,
            pow_challenge_ttl_s: 300,
            name_denylist: None,
            auth_new_key_nonce_share_pct: 25,
            trusted_client_header: None,
            trusted_proxy_source: None,
            allow_shared_client_address: false,
        }
    }
}

impl Config {
    /// Live nonces one key may hold in the replay window: per-key rate x skew x 2 (a nonce
    /// lives up to two skews when its timestamp is ahead) + the per-key burst. A key within
    /// its rate limit never hits this; it only stops one key from filling the shared memory.
    #[must_use]
    pub fn auth_nonce_quota_per_key(&self) -> usize {
        let n = u64::from(self.auth_key_per_s)
            .saturating_mul(self.clock_skew_s)
            .saturating_mul(2)
            .saturating_add(u64::from(self.auth_key_burst));
        usize::try_from(n).unwrap_or(usize::MAX)
    }

    /// Parse a TOML document; missing keys take defaults, unknown keys are an error.
    ///
    /// # Errors
    /// Returns [`ConfigError`] on syntax errors or unknown keys.
    pub fn from_toml(text: &str) -> Result<Self, ConfigError> {
        let c: Self = toml::from_str(text).map_err(|e| ConfigError(e.to_string()))?;
        c.validate()?;
        Ok(c)
    }

    /// The resume secret file: `resume_secret_path`, else `resume.key` next to `store_path`
    /// (`None` for an in-memory store).
    #[must_use]
    pub fn resume_secret_file(&self) -> Option<std::path::PathBuf> {
        if let Some(p) = &self.resume_secret_path {
            return Some(p.clone());
        }
        if self.store_path.as_os_str() == ":memory:" {
            return None;
        }
        let dir = self.store_path.parent().filter(|d| !d.as_os_str().is_empty()).unwrap_or(std::path::Path::new("."));
        Some(dir.join("resume.key"))
    }

    /// Check the limits are consistent (tag range, non-zero limits, burst covers a second).
    ///
    /// # Errors
    /// Returns [`ConfigError`] naming the first offending field.
    pub fn validate(&self) -> Result<(), ConfigError> {
        let bad = |m: &str| Err(ConfigError(m.to_string()));
        if self.tag_min > self.tag_max {
            return bad("tag_min must be <= tag_max");
        }
        if self.tag_min < 1000 || self.tag_max > 9999 {
            return bad("tag numbers must have four digits (1000 to 9999)");
        }
        if u64::from(self.max_owners_per_name) > u64::from(self.tag_max - self.tag_min) + 1 {
            return bad("max_owners_per_name exceeds the tag number range");
        }
        if self.audience.is_empty() || !self.audience.bytes().all(|b| b.is_ascii_graphic()) {
            return bad("audience must be a non-empty host name");
        }
        match (&self.trusted_client_header, &self.trusted_proxy_source) {
            (None, None) => {}
            (Some(h), Some(p)) => {
                if axum::http::HeaderName::try_from(h.as_str()).is_err() {
                    return bad("trusted_client_header is not a header name");
                }
                if p.parse::<std::net::IpAddr>().is_err() {
                    return bad("trusted_proxy_source is not an IP address");
                }
            }
            _ => return bad("trusted_client_header and trusted_proxy_source must be set together"),
        }
        if !(1..=100).contains(&self.auth_new_key_nonce_share_pct) {
            return bad("auth_new_key_nonce_share_pct must be 1 to 100");
        }
        if self.pow_base_difficulty == 0
            || self.pow_base_difficulty > self.pow_max_difficulty
            || self.pow_max_difficulty > 32
        {
            return bad("need 1 <= pow_base_difficulty <= pow_max_difficulty <= 32");
        }
        let nonzero: &[(&str, u64)] = &[
            ("max_friends", self.max_friends.into()),
            ("max_requests_sent", self.max_requests_sent.into()),
            ("max_requests_received", self.max_requests_received.into()),
            ("max_blocks", self.max_blocks.into()),
            ("friend_request_ttl_days", self.friend_request_ttl_days.into()),
            ("friend_req_key_per_min", self.friend_req_key_per_min.into()),
            ("friend_req_key_burst", self.friend_req_key_burst.into()),
            ("friend_req_addr_per_min", self.friend_req_addr_per_min.into()),
            ("friend_req_addr_burst", self.friend_req_addr_burst.into()),
            ("friend_cooldown_days", self.friend_cooldown_days.into()),
            ("friend_requests_per_target_per_day", self.friend_requests_per_target_per_day.into()),
            ("friend_write_per_min", self.friend_write_per_min.into()),
            ("friend_write_burst", self.friend_write_burst.into()),
            ("friend_read_per_min", self.friend_read_per_min.into()),
            ("friend_read_burst", self.friend_read_burst.into()),
            ("presence_ttl_s", self.presence_ttl_s),
            ("presence_key_per_min", self.presence_key_per_min.into()),
            ("presence_key_burst", self.presence_key_burst.into()),
            ("presence_max_entries", self.presence_max_entries as u64),
            ("events_wait_max_s", self.events_wait_max_s),
            ("events_waiters_max", self.events_waiters_max as u64),
            ("events_queue_cap", self.events_queue_cap as u64),
            ("events_ttl_s", self.events_ttl_s),
            ("events_max_keys", self.events_max_keys as u64),
            ("events_total_max", self.events_total_max as u64),
            ("events_waiters_per_addr", self.events_waiters_per_addr as u64),
            ("presence_announce_cooldown_s", self.presence_announce_cooldown_s),
            ("events_key_per_min", self.events_key_per_min.into()),
            ("events_key_burst", self.events_key_burst.into()),
            ("listing_ttl_s", self.listing_ttl_s),
            ("finder_create_per_min", self.finder_create_per_min.into()),
            ("finder_create_burst", self.finder_create_burst.into()),
            ("finder_write_per_min", self.finder_write_per_min.into()),
            ("finder_write_burst", self.finder_write_burst.into()),
            ("finder_read_per_min", self.finder_read_per_min.into()),
            ("finder_read_burst", self.finder_read_burst.into()),
            ("finder_addr_per_min", self.finder_addr_per_min.into()),
            ("finder_addr_burst", self.finder_addr_burst.into()),
            ("listings_max", self.listings_max as u64),
            ("finder_pending_per_listing", self.finder_pending_per_listing as u64),
            ("finder_joins_per_key", self.finder_joins_per_key as u64),
            ("finder_pending_per_addr48", self.finder_pending_per_addr48 as u64),
            ("relay_rooms_per_addr48", self.relay_rooms_per_addr48.into()),
            ("rooms_per_new_key", self.rooms_per_new_key.into()),
            ("finder_pending_max", self.finder_pending_max as u64),
            ("join_ttl_s", self.join_ttl_s),
            ("ticket_ttl_s", self.ticket_ttl_s),
            ("invite_ttl_s", self.invite_ttl_s),
            ("rooms_max", self.rooms_max as u64),
            ("room_ttl_s", self.room_ttl_s),
            ("relay_replay_window", self.relay_replay_window.into()),
            ("relay_room_bytes_per_s", self.relay_room_bytes_per_s.into()),
            ("relay_room_burst_bytes", self.relay_room_burst_bytes.into()),
            ("relay_players_per_room", self.relay_players_per_room.into()),
            ("relay_rooms_per_key", self.relay_rooms_per_key.into()),
            ("relay_rooms_per_addr", self.relay_rooms_per_addr.into()),
            ("relay_idle_s", self.relay_idle_s),
            ("relay_hello_per_s", self.relay_hello_per_s.into()),
            ("relay_hello_burst", self.relay_hello_burst.into()),
            ("relay_hello_per_src_per_s", self.relay_hello_per_src_per_s.into()),
            ("relay_hello_per_48_per_s", self.relay_hello_per_48_per_s.into()),
            ("relay_hello_per_32_per_s", self.relay_hello_per_32_per_s.into()),
            ("relay_join_per_src_per_s", self.relay_join_per_src_per_s.into()),
            ("relay_join_per_48_per_s", self.relay_join_per_48_per_s.into()),
            ("relay_join_per_32_per_s", self.relay_join_per_32_per_s.into()),
            ("relay_join_global_per_s", self.relay_join_global_per_s.into()),
            ("relay_join_global_burst", self.relay_join_global_burst.into()),
            ("relay_socket_buffer_bytes", self.relay_socket_buffer_bytes as u64),
            ("relay_log_every_s", self.relay_log_every_s),
            ("relay_room_bucket_bytes", self.relay_room_bucket_bytes.into()),
            ("relay_transfer_interval_s", self.relay_transfer_interval_s),
            ("relay_conn_pkts_per_s", self.relay_conn_pkts_per_s.into()),
            ("relay_conn_pkts_burst", self.relay_conn_pkts_burst.into()),
            ("relay_conn_bytes_per_s", self.relay_conn_bytes_per_s.into()),
            ("relay_conn_bytes_burst", self.relay_conn_bytes_burst.into()),
            ("relay_egress_bytes_per_s", self.relay_egress_bytes_per_s.into()),
            ("relay_queue_len", self.relay_queue_len as u64),
            ("resume_credential_ttl_s", self.resume_credential_ttl_s),
            ("resume_jobs_max", self.resume_jobs_max as u64),
            ("resume_lookup_timeout_ms", self.resume_lookup_timeout_ms),
            ("drain_s", self.drain_s),
            ("http_header_timeout_s", self.http_header_timeout_s),
            ("http_request_timeout_s", self.http_request_timeout_s),
            ("http_max_connections", self.http_max_connections as u64),
            ("clock_skew_s", self.clock_skew_s),
            ("body_limit_bytes", self.body_limit_bytes as u64),
            ("max_owners_per_name", self.max_owners_per_name.into()),
            ("tag_quarantine_days", self.tag_quarantine_days.into()),
            ("rename_interval_days", self.rename_interval_days.into()),
            (
                "name_new_owners_per_hour",
                self.name_new_owners_per_hour.into(),
            ),
            (
                "unused_account_ttl_days",
                self.unused_account_ttl_days.into(),
            ),
            ("keys_max", self.keys_max as u64),
            ("report_retention_days", self.report_retention_days.into()),
            ("report_per_min", self.report_per_min.into()),
            ("report_burst", self.report_burst.into()),
            ("report_daily_cap", self.report_daily_cap.into()),
            ("report_daily_cap_young", self.report_daily_cap_young.into()),
            ("report_mutes_per_reporter_per_day", self.report_mutes_per_reporter_per_day.into()),
            ("reports_max_rows", self.reports_max_rows.into()),
            ("report_window_hours", self.report_window_hours.into()),
            ("report_mute_threshold", self.report_mute_threshold.into()),
            ("report_mute_hours", self.report_mute_hours.into()),
            ("admin_actions_max", self.admin_actions_max.into()),
            ("admin_actions_retention_days", self.admin_actions_retention_days.into()),
            ("tag_max", self.tag_max.into()),
            ("auth_addr_per_s", self.auth_addr_per_s.into()),
            ("auth_addr_burst", self.auth_addr_burst.into()),
            ("auth_key_per_s", self.auth_key_per_s.into()),
            ("auth_key_burst", self.auth_key_burst.into()),
            ("auth_addr48_per_s", self.auth_addr48_per_s.into()),
            ("auth_addr48_burst", self.auth_addr48_burst.into()),
            ("auth_global_per_s", self.auth_global_per_s.into()),
            ("auth_global_burst", self.auth_global_burst.into()),
            ("auth_fail_per_src_per_s", self.auth_fail_per_src_per_s.into()),
            ("auth_fail_per_48_per_s", self.auth_fail_per_48_per_s.into()),
            ("auth_fail_per_32_per_s", self.auth_fail_per_32_per_s.into()),
            ("auth_fail_shared_per_s", self.auth_fail_shared_per_s.into()),
            ("auth_register_per_s", self.auth_register_per_s.into()),
            ("auth_register_burst", self.auth_register_burst.into()),
            (
                "auth_register_addr_per_s",
                self.auth_register_addr_per_s.into(),
            ),
            (
                "auth_register_addr_burst",
                self.auth_register_addr_burst.into(),
            ),
            (
                "auth_register_per_24_per_s",
                self.auth_register_per_24_per_s.into(),
            ),
            (
                "auth_register_per_16_per_s",
                self.auth_register_per_16_per_s.into(),
            ),
            (
                "pow_rate_threshold_per_min",
                self.pow_rate_threshold_per_min.into(),
            ),
            ("pow_challenge_ttl_s", self.pow_challenge_ttl_s),
        ];
        for &(name, v) in nonzero {
            if v == 0 {
                return Err(ConfigError(format!("{name} must be non-zero")));
            }
        }
        if self.report_window_hours > 24 * 30 {
            return bad("report_window_hours must be at most 720 (a reporter counts once per 30 days)");
        }
        if u64::from(self.admin_actions_max) < u64::from(self.report_auto_mute_max_per_day) + 100 {
            return bad("admin_actions_max must exceed report_auto_mute_max_per_day by at least 100 (the ceiling is counted from the audit table)");
        }
        if self.admin_label.is_empty() || self.admin_label.len() > 32 || !self.admin_label.bytes().all(|b| b.is_ascii_graphic()) {
            return bad("admin_label must be 1 to 32 printable ASCII characters");
        }
        if self.events_reserved_aged_pct > 90 {
            return bad("events_reserved_aged_pct must be 0 to 90");
        }
        if self.finder_pending_per_listing.saturating_add(self.finder_pending_friends_reserved) >= self.events_queue_cap {
            return bad(
                "finder_pending_per_listing + finder_pending_friends_reserved must be below events_queue_cap (a join flood must not flush the host's events)",
            );
        }
        if self.finder_reserved_aged_pct > 90 {
            return bad("finder_reserved_aged_pct must be 0 to 90");
        }
        if !self.known_roms.iter().all(|r| crate::finder::rom_ok(r)) {
            return bad("known_roms entries must be <eu|us|jp>-<40 lowercase hex> (SHA-1 of the ROM)");
        }
        // The no-amplification bound of JOIN (WELCOME plus a PEER per other member) holds up to 4.
        if self.relay_players_per_room < 2 || self.relay_players_per_room as usize > crate::relay::wire::MAX_PLAYERS {
            return bad("relay_players_per_room must be 2 to 4");
        }
        if !(1..=100).contains(&self.relay_member_share_pct) {
            return bad("relay_member_share_pct must be 1 to 100");
        }
        if self.relay_room_bucket_bytes < self.relay_room_bytes_per_s {
            return bad("relay_room_bucket_bytes must be >= relay_room_bytes_per_s");
        }
        if self.relay_room_burst_bytes < self.relay_room_bytes_per_s {
            return bad("relay_room_burst_bytes must be >= relay_room_bytes_per_s");
        }
        if self.relay_bind.parse::<std::net::SocketAddr>().is_err() {
            return bad("relay_bind must be an IP address and port");
        }
        if self.http_bind.parse::<std::net::SocketAddr>().is_err() {
            return bad("http_bind must be an IP address and port");
        }
        if !(1..=65_535).contains(&self.http_listen_backlog) {
            return bad("http_listen_backlog must be 1 to 65535");
        }
        if self.events_waiters_max >= self.http_max_connections {
            return bad("events_waiters_max must be below http_max_connections (each long-poll holds a connection)");
        }
        if self.relay_replay_window > 1 << 16 {
            return bad("relay_replay_window must be at most 65536");
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn defaults_match_spec() {
        let c = Config::default();
        assert_eq!((c.max_friends, c.max_requests_sent, c.max_requests_received), (200, 50, 50));
        assert_eq!((c.presence_ttl_s, c.listing_ttl_s, c.new_key_wait_s), (45, 60, 1800));
        assert_eq!((c.max_blocks, c.friend_request_ttl_days), (500, 30));
        assert_eq!((c.friend_req_key_per_min, c.friend_req_key_burst), (10, 10));
        assert_eq!((c.friend_req_addr_per_min, c.friend_req_addr_burst), (120, 60));
        assert_eq!((c.friend_cooldown_days, c.friend_requests_per_target_per_day), (30, 20));
        assert_eq!((c.friend_write_per_min, c.friend_write_burst), (30, 10));
        assert_eq!((c.friend_read_per_min, c.friend_read_burst), (60, 20));
        assert_eq!(c.relay_replay_window, 1024);
        assert_eq!((c.relay_room_bytes_per_s, c.relay_room_burst_bytes), (32768, 524_288));
        assert_eq!((c.relay_players_per_room, c.relay_rooms_per_key, c.relay_rooms_per_addr), (4, 2, 4));
        assert_eq!((c.relay_idle_s, c.clock_skew_s, c.body_limit_bytes), (30, 60, 65536));
        assert!(!c.relay_enabled);
        assert_eq!((c.relay_bind.as_str(), c.http_bind.as_str()), ("0.0.0.0:7777", "127.0.0.1:8080"));
        assert_eq!((c.relay_hello_per_s, c.relay_hello_per_src_per_s, c.relay_hello_per_48_per_s), (100_000, 20, 400));
        assert_eq!((c.relay_join_per_src_per_s, c.relay_join_per_48_per_s, c.relay_join_global_per_s), (5, 50, 1000));
        assert_eq!((c.relay_hello_per_32_per_s, c.relay_join_per_32_per_s), (4000, 200));
        assert_eq!((c.relay_room_bucket_bytes, c.relay_transfer_interval_s, c.relay_member_share_pct), (65_536, 30, 60));
        assert_eq!((c.relay_conn_pkts_per_s, c.relay_conn_pkts_burst, c.relay_socket_buffer_bytes), (200, 400, 4 << 20));
        assert_eq!((c.http_header_timeout_s, c.http_request_timeout_s, c.http_max_connections), (10, 15, 16_384));
        assert_eq!((c.tag_min, c.tag_max, c.max_owners_per_name), (1000, 9999, 9000));
        assert_eq!((c.tag_quarantine_days, c.rename_interval_days, c.report_retention_days), (60, 30, 30));
        assert!(c.trusted_client_header.is_none() && c.trusted_proxy_source.is_none());
        assert_eq!(c.audience, "localhost");
        assert_eq!((c.auth_addr_per_s, c.auth_addr_burst, c.auth_key_per_s, c.auth_key_burst), (50, 200, 10, 40));
        assert_eq!((c.auth_addr48_per_s, c.auth_addr48_burst), (200, 800));
        assert_eq!((c.auth_global_per_s, c.auth_global_burst), (6000, 12_000));
        assert_eq!((c.auth_register_per_s, c.auth_register_burst), (5, 20));
        assert_eq!(c.auth_new_key_nonce_share_pct, 25);
        assert_eq!(
            (c.auth_register_addr_per_s, c.auth_register_addr_burst),
            (1, 5)
        );
        assert_eq!((c.pow_base_difficulty, c.pow_max_difficulty), (16, 28));
        assert_eq!(
            (c.pow_rate_threshold_per_min, c.pow_challenge_ttl_s),
            (60, 300)
        );
        assert_eq!(
            (c.auth_register_per_24_per_s, c.auth_register_per_16_per_s),
            (2, 4)
        );
        assert_eq!(
            (
                c.name_new_owners_per_hour,
                c.unused_account_ttl_days,
                c.keys_max
            ),
            (60, 14, 2_000_000)
        );
        assert!(!c.allow_shared_client_address);
        assert!(c.name_denylist.is_none());
        assert_eq!((c.finder_pending_friends_reserved, c.finder_pending_per_addr48, c.relay_rooms_per_addr48), (4, 4, 8));
        assert_eq!((c.rooms_per_new_key, c.finder_reserved_aged_pct, c.known_roms.len()), (1, 20, 3));
        assert_eq!((c.min_build, c.listings_max, c.finder_pending_per_listing, c.finder_joins_per_key), (0, 20_000, 16, 4));
        assert_eq!((c.join_ttl_s, c.ticket_ttl_s, c.invite_ttl_s, c.room_ttl_s, c.rooms_max), (30, 30, 30, 120, 5000));
        assert_eq!((c.finder_create_per_min, c.finder_create_burst, c.finder_write_per_min, c.finder_write_burst), (6, 3, 60, 20));
        assert_eq!((c.finder_read_per_min, c.finder_read_burst, c.finder_addr_per_min, c.finder_addr_burst), (30, 10, 600, 200));
        let d = Config::from_toml("name_denylist = \"/etc/skypc/deny.txt\"\n").unwrap();
        assert_eq!(d.name_denylist.as_deref(), Some(std::path::Path::new("/etc/skypc/deny.txt")));
    }

    #[test]
    fn toml_overrides_and_rejects_unknown_keys() {
        let c = Config::from_toml("max_friends = 10\n").unwrap();
        assert_eq!(c.max_friends, 10);
        assert_eq!(c.max_requests_sent, 50);
        assert!(Config::from_toml("max_frends = 10\n").is_err());
        assert_eq!(Config::from_toml("").unwrap(), Config::default());
    }

    #[test]
    fn validate_accepts_defaults_and_rejects_nonsense() {
        assert!(Config::default().validate().is_ok());
        let bad = |f: fn(&mut Config)| {
            let mut c = Config::default();
            f(&mut c);
            assert!(c.validate().is_err());
        };
        bad(|c| c.tag_min = 5000);
        bad(|c| c.max_owners_per_name = 9001);
        bad(|c| c.max_friends = 0);
        bad(|c| c.max_blocks = 0);
        bad(|c| c.friend_cooldown_days = 0);
        bad(|c| c.friend_requests_per_target_per_day = 0);
        bad(|c| c.friend_write_per_min = 0);
        bad(|c| c.friend_write_burst = 0);
        bad(|c| c.friend_read_per_min = 0);
        bad(|c| c.friend_read_burst = 0);
        bad(|c| c.friend_request_ttl_days = 0);
        bad(|c| c.friend_req_key_per_min = 0);
        bad(|c| c.friend_req_key_burst = 0);
        bad(|c| c.friend_req_addr_per_min = 0);
        bad(|c| c.friend_req_addr_burst = 0);
        bad(|c| c.relay_replay_window = 0);
        bad(|c| c.relay_room_bytes_per_s = 0);
        bad(|c| c.relay_room_burst_bytes = 100);
        bad(|c| c.body_limit_bytes = 0);
        bad(|c| c.clock_skew_s = 0);
        bad(|c| c.audience.clear());
        bad(|c| c.audience = "a b".into());
        bad(|c| c.trusted_client_header = Some("CF-Connecting-IP".into()));
        bad(|c| c.trusted_proxy_source = Some("198.51.100.1".into()));
        bad(|c| {
            c.trusted_client_header = Some("CF-Connecting-IP".into());
            c.trusted_proxy_source = Some("not-an-ip".into());
        });
        bad(|c| {
            c.trusted_client_header = Some("bad header".into());
            c.trusted_proxy_source = Some("198.51.100.1".into());
        });
        let ok = Config {
            trusted_client_header: Some("CF-Connecting-IP".into()),
            trusted_proxy_source: Some("198.51.100.1".into()),
            ..Config::default()
        };
        assert!(ok.validate().is_ok());
        bad(|c| c.auth_global_burst = 0);
        bad(|c| c.auth_addr48_per_s = 0);
        bad(|c| c.auth_register_per_s = 0);
        bad(|c| c.auth_register_burst = 0);
        bad(|c| c.auth_new_key_nonce_share_pct = 0);
        bad(|c| c.auth_new_key_nonce_share_pct = 101);
        bad(|c| c.auth_addr_burst = 0);
        bad(|c| c.auth_key_per_s = 0);
        bad(|c| c.auth_register_addr_per_s = 0);
        bad(|c| c.auth_register_addr_burst = 0);
        bad(|c| c.pow_base_difficulty = 0);
        bad(|c| c.pow_base_difficulty = 29);
        bad(|c| c.pow_max_difficulty = 33);
        bad(|c| c.pow_rate_threshold_per_min = 0);
        bad(|c| c.auth_register_per_24_per_s = 0);
        bad(|c| c.auth_register_per_16_per_s = 0);
        bad(|c| c.name_new_owners_per_hour = 0);
        bad(|c| c.unused_account_ttl_days = 0);
        bad(|c| c.keys_max = 0);
        bad(|c| c.pow_challenge_ttl_s = 0);
        bad(|c| c.tag_min = 999);
        bad(|c| c.tag_max = 10_000);
        bad(|c| c.finder_pending_per_listing = 64);
        bad(|c| c.finder_pending_friends_reserved = 48);
        bad(|c| c.finder_reserved_aged_pct = 91);
        bad(|c| c.known_roms = vec!["eu-c838a5ad".into()]);
        bad(|c| c.relay_rooms_per_addr48 = 0);
        bad(|c| c.finder_joins_per_key = 0);
        bad(|c| c.join_ttl_s = 0);
        bad(|c| c.rooms_max = 0);
        bad(|c| c.relay_players_per_room = 1);
        bad(|c| c.relay_bind = "nowhere".into());
        bad(|c| c.http_bind = "localhost".into());
        bad(|c| c.http_listen_backlog = 0);
        bad(|c| c.http_listen_backlog = 65_536);
        bad(|c| c.events_waiters_max = c.http_max_connections);
        bad(|c| c.relay_egress_bytes_per_s = 0);
        bad(|c| c.relay_hello_burst = 0);
        bad(|c| c.relay_join_global_per_s = 0);
        bad(|c| c.relay_queue_len = 0);
        bad(|c| c.http_header_timeout_s = 0);
        bad(|c| c.relay_replay_window = 1 << 20);
        bad(|c| c.relay_players_per_room = 5);
        bad(|c| c.relay_member_share_pct = 0);
        bad(|c| c.relay_conn_pkts_per_s = 0);
        bad(|c| c.relay_room_bucket_bytes = 100);
        assert!(Config::from_toml("tag_min = 9000\ntag_max = 1000\n").is_err());
        assert!(Config::from_toml("relay_players_per_room = 0\n").is_err());
    }
}
