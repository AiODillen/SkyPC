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
    let c = Config::from_toml(&read("deploy/config.container.toml")).unwrap();
    assert_eq!(c.http_bind, "0.0.0.0:8080");
    assert_eq!(c.store_path, Path::new("/data/skypc.db"));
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
    // The four optional keys (unset by default) are shown as commented examples, never active.
    let optional = ["resume_secret_path", "name_denylist", "trusted_client_header", "trusted_proxy_source"];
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
    let want = Config { store_path: c.store_path.clone(), audience: c.audience.clone(), relay_enabled: true, ..d };
    assert_eq!(c, want);
}
