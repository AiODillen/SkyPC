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
    for k in keys {
        assert!(text.contains(&format!("{k} = ")), "deploy/config.toml does not mention {k}");
    }
    // The commented defaults are the real defaults: uncommenting all of them loads and changes nothing.
    let uncommented: String = text
        .lines()
        .filter(|l| !l.contains("(unset by default)"))
        .map(|l| match l.strip_prefix("# ") {
            Some(r) if r.split(" = ").next().is_some_and(|k| k.chars().all(|c| c.is_ascii_lowercase() || c.is_ascii_digit() || c == '_')) && r.contains(" = ") => r.to_string(),
            _ => l.to_string(),
        })
        .collect::<Vec<_>>()
        .join("\n");
    let c = Config::from_toml(&uncommented).unwrap();
    let d = Config::default();
    let want = Config { store_path: c.store_path.clone(), audience: c.audience.clone(), relay_enabled: true, ..d };
    assert_eq!(c, want);
}
