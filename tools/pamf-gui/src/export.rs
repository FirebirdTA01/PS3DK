//! Checking output targets against inputs and writing finished files via
//! `project_file::place` and `project_file::replace`.

use std::fs::File;
use std::io;
use std::path::{Path, PathBuf};

use project_file::place;
use project_file::replace::{self, Existing};

/// Append `.pam` when a file name has no extension, before checking it.
/// Folder-like spellings (`new/`, `new/.`, `.`, `..`, empty) are left unchanged
/// so `place::check` refuses them as folders.
pub fn with_default_pam(path: PathBuf) -> PathBuf {
    let last = path
        .as_os_str()
        .as_encoded_bytes()
        .rsplit(|&b| std::path::is_separator(b.into()))
        .next();
    if matches!(last, None | Some(b"" | b"." | b"..")) {
        return path;
    }
    if path.extension().is_none() {
        path.with_extension("pam")
    } else {
        path
    }
}

/// Check every target against all `sources` (refusing folders, symlinks, devices,
/// duplicate targets, and any file that is one of the inputs, directly or through links).
pub fn check_sources(targets: &[PathBuf], sources: &[PathBuf]) -> Result<(), String> {
    if targets.is_empty() {
        return Err("no output file is chosen".into());
    }
    let src_refs: Vec<&Path> = sources.iter().map(PathBuf::as_path).collect();
    for (i, target) in targets.iter().enumerate() {
        place::check(target, target, &src_refs, true)?;
        // A project or input removed since it was opened still owns its name.
        if sources.contains(target) {
            return Err(format!("{} is an input and the output", target.display()));
        }
        for prev in &targets[..i] {
            if target == prev {
                return Err(format!("the two outputs {} and {} are the same file", prev.display(), target.display()));
            }
        }
    }
    Ok(())
}

/// Check all `targets` against `sources`, then snapshot every existing regular file
/// (with its identity) that the replace question must name.
pub fn prepare(targets: &[PathBuf], sources: &[PathBuf]) -> Result<Vec<Existing>, String> {
    check_sources(targets, sources)?;
    replace::existing(targets)
}

/// Re-check all `targets` against `sources` right before writing, then write all
/// `files` via `project_file::replace::write_files`, which verifies each file's
/// identity against `replace` and restores old files if any step fails.
pub fn write_checked(
    files: &[(PathBuf, Vec<u8>)],
    sources: &[PathBuf],
    replace: &[Existing],
) -> Result<(), String> {
    write_checked_with(files, sources, replace, &mut replace::write_synced, &mut |from, to| std::fs::rename(from, to))
}

/// [`write_checked`] with hooks on writing and renaming, for testing races and rollback.
pub fn write_checked_with(
    files: &[(PathBuf, Vec<u8>)],
    sources: &[PathBuf],
    replace: &[Existing],
    write: &mut dyn FnMut(&Path, &mut File, &[u8]) -> io::Result<()>,
    rename: &mut dyn FnMut(&Path, &Path) -> io::Result<()>,
) -> Result<(), String> {
    let targets: Vec<PathBuf> = files.iter().map(|(p, _)| p.clone()).collect();
    check_sources(&targets, sources)?;
    replace::write_files_with(files, replace, write, rename)
}

#[cfg(test)]
mod tests {
    use std::fs;

    use super::*;

    #[test]
    fn default_pam_extension_leaves_existing_and_folder_spellings_alone() {
        assert_eq!(with_default_pam(PathBuf::from("dir/film")), PathBuf::from("dir/film.pam"));
        assert_eq!(with_default_pam(PathBuf::from("dir/film.pam")), PathBuf::from("dir/film.pam"));
        assert_eq!(with_default_pam(PathBuf::from("dir/film.pamf")), PathBuf::from("dir/film.pamf"));
        assert_eq!(with_default_pam(PathBuf::from("dir/new/")), PathBuf::from("dir/new/"));
        assert_eq!(with_default_pam(PathBuf::from("dir/new/.")), PathBuf::from("dir/new/."));
        assert_eq!(with_default_pam(PathBuf::from(".")), PathBuf::from("."));
        assert_eq!(with_default_pam(PathBuf::from("..")), PathBuf::from(".."));
        #[cfg(windows)]
        {
            assert_eq!(with_default_pam(PathBuf::from(r"dir\new\")), PathBuf::from(r"dir\new\"));
            assert_eq!(with_default_pam(PathBuf::from(r"dir\new\.")), PathBuf::from(r"dir\new\."));
        }
    }

    #[test]
    fn check_and_write_refuse_inputs_links_changed_files_and_unconfirmed_files() {
        let dir = tempfile::tempdir().unwrap();
        let src = dir.path().join("in.h264");
        fs::write(&src, b"source").unwrap();
        let out0 = dir.path().join("stream-0.h264");
        let out1 = dir.path().join("stream-1.pcm");

        // Fresh targets: nothing existing, write succeeds.
        assert!(prepare(&[out0.clone(), out1.clone()], &[src.clone()]).unwrap().is_empty());
        write_checked(&[(out0.clone(), b"v0".to_vec()), (out1.clone(), b"a1".to_vec())], &[src.clone()], &[]).unwrap();
        assert_eq!(fs::read(&out0).unwrap(), b"v0");
        assert_eq!(fs::read(&out1).unwrap(), b"a1");

        // Replacing only out0 confirmed, while out1 also exists -> refused, both untouched.
        let only_out0 = prepare(&[out0.clone()], &[src.clone()]).unwrap();
        let err = write_checked(
            &[(out0.clone(), b"v2".to_vec()), (out1.clone(), b"a2".to_vec())],
            &[src.clone()],
            &only_out0,
        )
        .unwrap_err();
        assert!(err.contains("stream-1.pcm") && err.contains("exists already"), "{err}");
        assert_eq!(fs::read(&out0).unwrap(), b"v0");
        assert_eq!(fs::read(&out1).unwrap(), b"a1");

        // Confirmed out0 replaced by a different file between question and write -> refused!
        let confirmed_both = prepare(&[out0.clone(), out1.clone()], &[src.clone()]).unwrap();
        let replacement = dir.path().join("swapped.bin");
        fs::write(&replacement, b"different-content").unwrap();
        fs::rename(&replacement, &out0).unwrap();
        let err = write_checked(
            &[(out0.clone(), b"v3".to_vec()), (out1.clone(), b"a3".to_vec())],
            &[src.clone()],
            &confirmed_both,
        )
        .unwrap_err();
        assert!(err.contains("not the file any more"), "{err}");
        assert_eq!(fs::read(&out0).unwrap(), b"different-content");
        assert_eq!(fs::read(&out1).unwrap(), b"a1");

        // Hard link to input is refused.
        let link = dir.path().join("hard.pam");
        fs::hard_link(&src, &link).unwrap();
        let err = prepare(&[link.clone()], &[src.clone()]).unwrap_err();
        assert!(err.contains("is an input and the output"), "{err}");
        assert_eq!(fs::read(&src).unwrap(), b"source");

        // Symlink to unrelated file is refused as non-regular.
        #[cfg(unix)]
        {
            let other = dir.path().join("other.bin");
            fs::write(&other, b"keep").unwrap();
            let sym = dir.path().join("sym.pam");
            std::os::unix::fs::symlink(&other, &sym).unwrap();
            let err = prepare(&[sym.clone()], &[src.clone()]).unwrap_err();
            assert!(err.contains("not a regular file"), "{err}");
            assert_eq!(fs::read(&other).unwrap(), b"keep");
        }
    }

    #[test]
    fn unconfirmed_second_target_appearing_mid_write_is_refused_and_first_stays_intact() {
        let dir = tempfile::tempdir().unwrap();
        let src = dir.path().join("in.pam");
        fs::write(&src, b"source").unwrap();
        let out0 = dir.path().join("stream-0.h264");
        let out1 = dir.path().join("stream-1.pcm");
        fs::write(&out0, b"old-video").unwrap();

        // Only out0 exists and is confirmed; out1 is free at prepare() time.
        let confirmed = prepare(&[out0.clone(), out1.clone()], &[src.clone()]).unwrap();
        assert_eq!(confirmed.len(), 1);
        assert_eq!(confirmed[0].path, out0);

        let mut writes = 0usize;
        let out1_appear = out1.clone();
        let err = write_checked_with(
            &[(out0.clone(), b"new-video".to_vec()), (out1.clone(), b"new-audio".to_vec())],
            &[src.clone()],
            &confirmed,
            &mut |path, file, bytes| {
                writes += 1;
                replace::write_synced(path, file, bytes)?;
                if writes == 1 {
                    // Unconfirmed stream-1.pcm appears while temporary files are written!
                    fs::write(&out1_appear, b"appeared-mid-write")?;
                }
                Ok(())
            },
            &mut |from, to| fs::rename(from, to),
        )
        .unwrap_err();

        assert!(err.contains("stream-1.pcm") && err.contains("exists already"), "{err}");
        assert_eq!(fs::read(&out0).unwrap(), b"old-video", "first file must be restored");
        assert_eq!(fs::read(&out1).unwrap(), b"appeared-mid-write", "unconfirmed second file must stay untouched");
        // Only in.pam, stream-0.h264, stream-1.pcm remain — no temp files left behind.
        assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 3);
    }

    #[test]
    fn multi_file_write_restores_first_file_when_second_rename_fails() {
        let dir = tempfile::tempdir().unwrap();
        let src = dir.path().join("in.pam");
        fs::write(&src, b"source").unwrap();
        let out0 = dir.path().join("stream-0.h264");
        let out1 = dir.path().join("stream-1.pcm");
        fs::write(&out0, b"old-video").unwrap();
        fs::write(&out1, b"old-audio").unwrap();

        let confirmed = prepare(&[out0.clone(), out1.clone()], &[src.clone()]).unwrap();
        assert_eq!(confirmed.len(), 2);

        let mut renames = 0usize;
        let err = write_checked_with(
            &[(out0.clone(), b"new-video".to_vec()), (out1.clone(), b"new-audio".to_vec())],
            &[src.clone()],
            &confirmed,
            &mut replace::write_synced,
            &mut |from, to| {
                renames += 1;
                // 1: out0 -> .old, 2: .new -> out0, 3: out1 -> .old, 4: .new -> out1 (fail!)
                if renames == 4 {
                    return Err(io::Error::other("simulated rename failure"));
                }
                fs::rename(from, to)
            },
        )
        .unwrap_err();

        assert!(err.contains("simulated rename failure"), "{err}");
        assert_eq!(fs::read(&out0).unwrap(), b"old-video", "first file must be rolled back");
        assert_eq!(fs::read(&out1).unwrap(), b"old-audio", "second file must be rolled back");
        assert_eq!(fs::read_dir(dir.path()).unwrap().count(), 3);
    }
}
