//! Smoke test: the binary starts and reports its version.

use std::process::Command;

#[test]
fn binary_prints_version() {
    let out = Command::new(env!("CARGO_BIN_EXE_skypc-server"))
        .arg("--version")
        .output()
        .expect("run skypc-server");
    assert!(out.status.success());
    assert_eq!(
        String::from_utf8_lossy(&out.stdout).trim(),
        "skypc-server 0.1.0"
    );
}
