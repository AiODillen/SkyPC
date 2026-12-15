//! The shipped example configs load, and `deploy/config.toml` mentions every `Config` key with its default.
#![allow(clippy::unwrap_used, clippy::expect_used, clippy::indexing_slicing)]

use std::path::Path;

use skypc_server::Config;

fn read(rel: &str) -> String {
    std::fs::read_to_string(Path::new(env!("CARGO_MANIFEST_DIR")).join(rel)).unwrap()
}

#[test]
fn example_configs_load() {
    let c = Config::from_toml(&read("deploy/config.toml")).unwrap();
    assert_eq!(c.audience, "online.example.org");
    assert!(c.relay_enabled);
    // Review C2: the systemd example ships the proxy header pair active (nginx.conf/Caddyfile set
    // X-Real-IP from 127.0.0.1) and so starts; the container example needs an explicit choice.
    assert_eq!(c.trusted_client_header.as_deref(), Some("X-Real-IP"));
    assert_eq!(c.trusted_proxy_source.as_deref(), Some("127.0.0.1"));
    assert!(!c.allow_shared_client_address);
    assert_eq!(skypc_server::run::check_client_address(&c), Ok(()));
    let nginx = read("deploy/nginx.conf");
    assert!(
        nginx.contains("proxy_set_header X-Real-IP $remote_addr"),
        "nginx.conf sets the header the config trusts"
    );
    assert!(
        read("deploy/Caddyfile").contains("X-Real-IP"),
        "Caddyfile sets the header the config trusts"
    );
    let c = Config::from_toml(&read("deploy/config.container.toml")).unwrap();
    assert_eq!(c.http_bind, "0.0.0.0:8080");
    assert_eq!(c.store_path, Path::new("/data/skypc.db"));
    let e = skypc_server::run::check_client_address(&c).unwrap_err();
    assert!(e.contains("allow_shared_client_address"), "{e}");
}

#[test]
fn example_config_lists_every_key() {
    let src = read("src/config.rs");
    let start = src.find("pub struct Config {").unwrap();
    let end = src.find("impl Default for Config").unwrap();
    let keys: Vec<&str> = src[start..end]
        .lines()
        .filter_map(|l| l.trim().strip_prefix("pub ").filter(|r| !r.starts_with("struct"))?.split(':').next())
        .collect();
    assert!(keys.len() > 100, "{}", keys.len());
    let text = read("deploy/config.toml");
    // A key is documented by a line `key = value` or `# key = value` (anchored at the line start).
    let documents = |k: &str| {
        text.lines().any(|l| {
            let l = l.trim_start();
            let l = l.strip_prefix('#').unwrap_or(l).trim_start();
            l.strip_prefix(k).is_some_and(|r| r.trim_start().starts_with('='))
        })
    };
    for k in keys {
        assert!(documents(k), "deploy/config.toml does not document {k}");
    }
    // The optional keys (unset by default) are shown as commented examples, never active.
    let optional = ["resume_secret_path", "name_denylist"];
    for k in optional {
        assert!(text.lines().any(|l| l.trim_start().strip_prefix("# ").is_some_and(|r| r.starts_with(&format!("{k} = ")))), "{k} needs a `# {k} = ...` example");
        assert!(!text.lines().any(|l| l.starts_with(&format!("{k} = "))), "{k} must stay commented");
    }
    // The commented defaults are the real defaults: uncommenting all of them loads and changes nothing.
    let uncommented: String = text
        .lines()
        .map(|l| match l.strip_prefix("# ") {
            Some(r)
                if r.contains(" = ")
                    && !optional.iter().any(|k| r.starts_with(&format!("{k} = ")))
                    && r.split(" = ").next().is_some_and(|k| k.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_')) =>
            {
                r.to_string()
            }
            _ => l.to_string(),
        })
        .collect::<Vec<_>>()
        .join("\n");
    let c = Config::from_toml(&uncommented).unwrap();
    let d = Config::default();
    let want = Config {
        store_path: c.store_path.clone(),
        audience: c.audience.clone(),
        relay_enabled: true,
        trusted_client_header: Some("X-Real-IP".into()),
        trusted_proxy_source: Some("127.0.0.1".into()),
        ..d
    };
    assert_eq!(c, want);
}

/// Review I3: the shipped nftables file must not load until the relay addresses are set
/// (placeholders would match nothing, silently), and it warns about notrack under DNAT.
#[test]
fn nftables_example_refuses_to_load_until_edited() {
    let text = read("deploy/nftables.conf");
    for v in ["relay_v4", "relay_v6"] {
        assert!(
            !text
                .lines()
                .any(|l| l.trim_start().starts_with(&format!("define {v}"))),
            "{v} must not be defined as shipped"
        );
        assert!(
            text.lines()
                .any(|l| l.starts_with(&format!("# define {v} = "))),
            "the commented `# define {v} = ` line the sed step edits"
        );
        assert!(text.contains(&format!("${v}")), "rules use ${v}");
    }
    assert!(text.contains("define relay_port = 7777"));
    assert!(
        text.contains("CONTAINERS WITH DNAT") && text.contains("--network host"),
        "the notrack/DNAT warning"
    );
    let runbook = read("docs/RUNBOOK.md");
    assert!(
        runbook.contains("s/^# define relay_v4 = .*/"),
        "RUNBOOK documents the sed step for `nft -c`"
    );
}

/// Minor 10: tokio's signal driver needs a socketpair(AF_UNIX); the unit must allow it.
#[test]
fn systemd_unit_allows_af_unix_for_the_signal_driver() {
    let unit = read("deploy/skypc-server.service");
    let line = unit
        .lines()
        .find(|l| l.starts_with("RestrictAddressFamilies="))
        .unwrap();
    for f in ["AF_UNIX", "AF_INET", "AF_INET6"] {
        assert!(line.split(['=', ' ']).any(|w| w == f), "{line} lacks {f}");
    }
}
