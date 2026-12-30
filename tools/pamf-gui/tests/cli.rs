//! The command line must work without opening a desktop window.

use std::path::PathBuf;
use std::process::Command;

#[test]
fn the_command_line_needs_no_screen() {
    let program = match std::env::var_os("PS3DK_TEST_PROGRAM_DIR").filter(|dir| !dir.is_empty()) {
        Some(dir) => std::env::current_dir().unwrap().join(dir)
            .join(format!("pamf-gui{}", std::env::consts::EXE_SUFFIX)),
        None => PathBuf::from(env!("CARGO_BIN_EXE_pamf-gui")),
    };
    let run = |arg: &str| {
        Command::new(&program)
            .arg(arg)
            .env_remove("DISPLAY")
            .env_remove("WAYLAND_DISPLAY")
            .output()
            .unwrap()
    };
    for arg in ["--version", "-v"] {
        let out = run(arg);
        assert!(out.status.success(), "{out:?}");
        assert_eq!(out.stdout, format!("pamf-gui {}\n", ps3dk_version::VERSION).as_bytes());
    }
    assert_eq!(run("--nonsense").status.code(), Some(2));
}
