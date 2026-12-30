//! Writing the finished files: all of them or none.

use std::path::{Path, PathBuf};

pub use project_file::replace::{existing, exists, write_files, write_files_with, write_synced, Existing};

/// The files that an export writes: `STEM.EXT`, or for two channels `STEM_L.EXT`
/// and `STEM_R.EXT`, as `vagconv encode` names them.
pub fn output_paths(folder: &Path, stem: &str, extension: &str, channels: usize) -> Result<Vec<PathBuf>, String> {
    let stem = stem.trim();
    if stem.is_empty() {
        return Err("type a file name".into());
    }
    if let Some(c) = stem.chars().find(|c| c.is_control() || "<>:\"/\\|?*".contains(*c)) {
        return Err(format!("a file name cannot have the character {c:?}"));
    }
    let names = if channels == 2 {
        vec![format!("{stem}_L.{extension}"), format!("{stem}_R.{extension}")]
    } else {
        vec![format!("{stem}.{extension}")]
    };
    Ok(names.into_iter().map(|n| folder.join(n)).collect())
}

/// Whether a WAV file can hold a sound of `len` samples per channel.  Its size
/// fields have 32 bits, and the first also counts 36 bytes of the header.  A long
/// VAG can be too much: it grows to three and a half times its size.
pub fn check_wav(len: u64, channels: u64, rate: u32) -> Result<(), String> {
    let small = |bytes: Option<u64>| bytes.is_some_and(|bytes| bytes <= u64::from(u32::MAX));
    if !small(len.checked_mul(2 * channels).and_then(|bytes| bytes.checked_add(36))) {
        return Err("the sound is too long for a WAV file, which holds at most 4 GB".into());
    }
    if !small((2 * channels).checked_mul(u64::from(rate))) {
        return Err(format!("a WAV file cannot have the sample rate {rate} Hz"));
    }
    Ok(())
}
