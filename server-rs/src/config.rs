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
    /// Presence entry lifetime, seconds.
    pub presence_ttl_s: u64,
    /// Public listing lifetime, seconds.
    pub listing_ttl_s: u64,
    /// Wait before a new key may send friend requests or list publicly, seconds.
    pub new_key_wait_s: u64,
    /// Relay replay window (packets).
    pub relay_replay_window: u32,
    /// Relay sustained rate per room, bytes per second.
    pub relay_room_bytes_per_s: u32,
    /// Relay burst per room, bytes (sized for a save).
    pub relay_room_burst_bytes: u32,
    /// Players per room.
    pub relay_players_per_room: u32,
    /// Rooms per key.
    pub relay_rooms_per_key: u32,
    /// Rooms per client address.
    pub relay_rooms_per_addr: u32,
    /// Idle room member dropped after, seconds.
    pub relay_idle_s: u64,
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
    /// Rename allowed once per this many days.
    pub rename_interval_days: u32,
    /// Report retention, days.
    pub report_retention_days: u32,
    /// Header carrying the real client address behind a reverse proxy; off (None) by default.
    pub trusted_client_header: Option<String>,
    /// Only trust that header when the peer is this proxy; off (None) by default.
    pub trusted_proxy_source: Option<String>,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            max_friends: 200,
            max_requests_sent: 50,
            max_requests_received: 50,
            presence_ttl_s: 45,
            listing_ttl_s: 60,
            new_key_wait_s: 30 * 60,
            relay_replay_window: 1024,
            relay_room_bytes_per_s: 32 * 1024,
            relay_room_burst_bytes: 512 * 1024,
            relay_players_per_room: 4,
            relay_rooms_per_key: 2,
            relay_rooms_per_addr: 4,
            relay_idle_s: 30,
            clock_skew_s: 60,
            body_limit_bytes: 64 * 1024,
            tag_min: 1000,
            tag_max: 9999,
            max_owners_per_name: 9000,
            tag_quarantine_days: 60,
            rename_interval_days: 30,
            report_retention_days: 30,
            trusted_client_header: None,
            trusted_proxy_source: None,
        }
    }
}

impl Config {
    /// Parse a TOML document; missing keys take defaults, unknown keys are an error.
    ///
    /// # Errors
    /// Returns [`ConfigError`] on syntax errors or unknown keys.
    pub fn from_toml(text: &str) -> Result<Self, ConfigError> {
        toml::from_str(text).map_err(|e| ConfigError(e.to_string()))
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
        assert_eq!(c.relay_replay_window, 1024);
        assert_eq!((c.relay_room_bytes_per_s, c.relay_room_burst_bytes), (32768, 524_288));
        assert_eq!((c.relay_players_per_room, c.relay_rooms_per_key, c.relay_rooms_per_addr), (4, 2, 4));
        assert_eq!((c.relay_idle_s, c.clock_skew_s, c.body_limit_bytes), (30, 60, 65536));
        assert_eq!((c.tag_min, c.tag_max, c.max_owners_per_name), (1000, 9999, 9000));
        assert_eq!((c.tag_quarantine_days, c.rename_interval_days, c.report_retention_days), (60, 30, 30));
        assert!(c.trusted_client_header.is_none() && c.trusted_proxy_source.is_none());
    }

    #[test]
    fn toml_overrides_and_rejects_unknown_keys() {
        let c = Config::from_toml("max_friends = 10\n").unwrap();
        assert_eq!(c.max_friends, 10);
        assert_eq!(c.max_requests_sent, 50);
        assert!(Config::from_toml("max_frends = 10\n").is_err());
        assert_eq!(Config::from_toml("").unwrap(), Config::default());
    }
}
