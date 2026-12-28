//! Where the tests find the pamftool program.

use std::path::PathBuf;

/// Cargo fixes the path when it builds the tests.  Tests that were built on another
/// system, where that path does not exist, take the folder of the program from
/// PS3DK_TEST_PROGRAM_DIR.
pub fn pamftool() -> PathBuf {
    match std::env::var_os("PS3DK_TEST_PROGRAM_DIR") {
        Some(dir) => PathBuf::from(dir).join(format!("pamftool{}", std::env::consts::EXE_SUFFIX)),
        None => env!("CARGO_BIN_EXE_pamftool").into(),
    }
}
