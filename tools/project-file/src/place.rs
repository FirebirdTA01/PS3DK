//! Putting an output in its place, without ever touching a file that it is made from.

use std::fs;
use std::io::{self, Write};
use std::path::{Path, PathBuf};

fn check_file_name(shown: &Path) -> Result<(), String> {
    // Path drops the end of "new/" and "new/.", and a file "new" would be made.
    let last = shown.as_os_str().as_encoded_bytes().rsplit(|&b| std::path::is_separator(b.into())).next();
    if matches!(last, None | Some(b"" | b"." | b"..")) {
        return Err(format!("{} names a folder, not a file", shown.display()));
    }
    Ok(())
}

/// Whether an output may be written at `path`: the place is free, or a regular file is
/// there and `force` is given.  The messages name it as `shown`.
pub fn may_write(path: &Path, shown: &Path, force: bool) -> Result<(), String> {
    check_file_name(shown)?;
    match fs::symlink_metadata(path) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(()),
        Err(e) => Err(format!("cannot write {}: {e}", shown.display())),
        Ok(md) => {
            if !md.is_file() {
                return Err(format!("{} is not a regular file; refusing to write it", shown.display()));
            }
            if !force {
                return Err(format!("{} exists; pass --force to overwrite it", shown.display()));
            }
            Ok(())
        }
    }
}

/// [`may_write`], and the file that is there is none of the `sources`, whatever names or
/// links lead to it.  One that cannot be told from them stays.
pub fn check(path: &Path, shown: &Path, sources: &[&Path], force: bool) -> Result<(), String> {
    may_write(path, shown, force)?;
    match fs::symlink_metadata(path) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(()),
        Err(e) => return Err(format!("cannot write {}: {e}", shown.display())),
        Ok(_) => {}
    }
    for source in sources {
        let unknown = |e: io::Error| format!("cannot tell whether {} is {}: {e}", shown.display(), source.display());
        // Only a regular file can be the output; opening a pipe again could wait for ever.
        if !fs::metadata(source).map_err(unknown)?.is_file() {
            continue;
        }
        match same_file::is_same_file(path, source) {
            Ok(false) => {}
            Ok(true) => return Err(format!("{} is an input and the output: it is the same file as {}", shown.display(), source.display())),
            Err(e) => return Err(unknown(e)),
        }
    }
    Ok(())
}

/// Write a file into a folder that is there.  The data is written under another name and
/// takes its place when it is complete, so an old file stays when something fails.
pub fn write(path: &Path, data: &[u8], sources: &[&Path], force: bool) -> Result<(), String> {
    write_all(&[(path, data)], sources, force)
}

/// Write one or more files into folders that are there.  Every output is checked before
/// the first temporary file is written, and checked again after every temporary file is
/// complete and before any of them takes its place.  If putting a later file in its place
/// fails, the error names the file(s) already written; nothing is taken back.
pub fn write_all(files: &[(&Path, &[u8])], sources: &[&Path], force: bool) -> Result<(), String> {
    write_all_with(files, sources, force, |_, _| {})
}

/// Where a test can step in.
#[derive(Clone, Copy, PartialEq)]
enum Step {
    /// The data is complete under its other name.
    Written,
    /// The last check was good.
    Checked,
}

fn failed(shown: &Path, e: io::Error) -> String {
    match e.kind() {
        io::ErrorKind::AlreadyExists => format!("{} exists; pass --force to overwrite it", shown.display()),
        _ => format!("cannot write {}: {e}", shown.display()),
    }
}

fn check_targets(targets: &[(PathBuf, PathBuf, &Path)], sources: &[&Path], force: bool) -> Result<(), String> {
    for (i, (_, path, shown)) in targets.iter().enumerate() {
        check(path, shown, sources, force)?;
        for (_, prev_path, prev_shown) in &targets[..i] {
            if path == prev_path {
                return Err(format!("the two outputs {} and {} are the same file", prev_shown.display(), shown.display()));
            }
            if path.exists() && prev_path.exists() {
                let unknown = |e: io::Error| format!("cannot tell whether {} is {}: {e}", prev_shown.display(), shown.display());
                if same_file::is_same_file(path, prev_path).map_err(unknown)? {
                    return Err(format!("the two outputs {} and {} are the same file", prev_shown.display(), shown.display()));
                }
            }
        }
    }
    Ok(())
}

fn write_all_with(
    files: &[(&Path, &[u8])],
    sources: &[&Path],
    force: bool,
    at: impl Fn(Step, &[PathBuf]),
) -> Result<(), String> {
    let mut targets: Vec<(PathBuf, PathBuf, &Path)> = Vec::with_capacity(files.len());
    for &(shown, _) in files {
        check_file_name(shown)?;
        let name = shown.file_name().ok_or_else(|| format!("{} names no file", shown.display()))?;
        let folder = shown.parent().filter(|folder| !folder.as_os_str().is_empty()).unwrap_or(Path::new("."));
        // The real folder: a path like "in/new/.." can mean another one than at the first
        // check, which was made before "new" was there.
        let folder = fs::canonicalize(folder).map_err(|e| failed(shown, e))?;
        let path = folder.join(name);
        targets.push((folder, path, shown));
    }
    check_targets(&targets, sources, force)?;

    let mut staged = Vec::with_capacity(files.len());
    for (&(shown, data), (folder, path, _)) in files.iter().zip(&targets) {
        let mut builder = tempfile::Builder::new();
        builder.prefix(".ps3dk-").suffix(".tmp");
        // The rights of every new file; without this only the owner could read it.
        #[cfg(unix)]
        builder.permissions(std::os::unix::fs::PermissionsExt::from_mode(0o666));
        // It is removed when it is dropped before it has its place.
        let mut file = builder.tempfile_in(folder).map_err(|e| failed(shown, e))?;
        file.write_all(data).and_then(|()| file.as_file().sync_all()).map_err(|e| failed(shown, e))?;
        staged.push((file, path.as_path(), shown));
    }

    let target_paths: Vec<PathBuf> = targets.iter().map(|(_, p, _)| p.clone()).collect();
    at(Step::Written, &target_paths);
    check_targets(&targets, sources, force)?;
    at(Step::Checked, &target_paths);

    // Without force a file that has just appeared must stay: persist_noclobber never replaces one.
    let mut placed: Vec<&Path> = Vec::with_capacity(staged.len());
    for (file, path, shown) in staged {
        let res = if force { file.persist(path) } else { file.persist_noclobber(path) };
        if let Err(e) = res {
            let msg = failed(shown, e.error);
            if placed.is_empty() {
                return Err(msg);
            }
            let already = placed.iter().map(|p| p.display().to_string()).collect::<Vec<_>>().join(", ");
            return Err(format!("{msg} ({already} is already written)"));
        }
        placed.push(shown);
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Something else changes the place while the file is written.
    #[test]
    fn a_file_that_appears_late_is_kept() {
        let dir = std::env::temp_dir().join(format!("project-file-place-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let (source, out) = (dir.join("source"), dir.join("out"));
        fs::write(&source, "source").unwrap();
        let read = |path: &Path| fs::read_to_string(path).unwrap();
        let names = || fs::read_dir(&dir).unwrap().count();
        let write = |force: bool, at: Step, act: &dyn Fn(&Path)| {
            let _ = fs::remove_file(&out);
            write_all_with(&[(&out, b"new")], &[&source], force, |step, paths| if step == at { act(&paths[0]) })
        };

        for at in [Step::Written, Step::Checked] {
            let got = write(false, at, &|path| fs::write(path, "late").unwrap()).unwrap_err();
            assert!(got.contains("exists; pass --force") && read(&out) == "late" && names() == 2, "{got}");
        }
        // Another build of the same output is replaced whole with --force, a source is not.
        for at in [Step::Written, Step::Checked] {
            write(true, at, &|path| fs::write(path, "a late and longer file").unwrap()).unwrap();
            assert!(read(&out) == "new" && names() == 2);
        }
        let got = write(true, Step::Written, &|path| fs::hard_link(&source, path).unwrap()).unwrap_err();
        assert!(got.contains("is an input and the output") && read(&out) == "source" && names() == 2, "{got}");
        // A source that is gone cannot be compared.
        let got = write(true, Step::Written, &|path| {
            fs::write(path, "late").unwrap();
            fs::rename(&source, dir.join("moved")).unwrap();
        })
        .unwrap_err();
        assert!(got.contains("cannot tell whether") && read(&out) == "late" && names() == 2, "{got}");
        fs::rename(dir.join("moved"), &source).unwrap();
        write(false, Step::Written, &|_| {}).unwrap();
        assert!(read(&out) == "new" && read(&source) == "source" && names() == 2);
        let _ = fs::remove_dir_all(&dir);
    }

    /// A pair of outputs is checked together; if the second cannot take its place after
    /// the first already did, the error names the first file and does not take it back.
    #[test]
    fn a_pair_is_checked_together_and_reports_partial_placement() {
        let dir = std::env::temp_dir().join(format!("project-file-pair-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let (source, left, right) = (dir.join("source"), dir.join("out_L.vag"), dir.join("out_R.vag"));
        fs::write(&source, "source").unwrap();
        let read = |path: &Path| fs::read_to_string(path).unwrap();
        let names = || fs::read_dir(&dir).unwrap().count();
        let pair = [(&left as &Path, &b"new_L"[..]), (&right as &Path, &b"new_R"[..])];

        // Second file appears before the second check: neither file is written, no .tmp left.
        let got = write_all_with(&pair, &[&source], false, |step, paths| {
            if step == Step::Written {
                fs::write(&paths[1], "late_R").unwrap();
            }
        })
        .unwrap_err();
        assert!(got.contains("exists; pass --force") && !left.exists() && read(&right) == "late_R" && names() == 2, "{got}");
        let _ = fs::remove_file(&right);

        // Second file becomes a hard link to source before the second check: neither written even with --force.
        let got = write_all_with(&pair, &[&source], true, |step, paths| {
            if step == Step::Written {
                fs::hard_link(&source, &paths[1]).unwrap();
            }
        })
        .unwrap_err();
        assert!(got.contains("is an input and the output") && !left.exists() && read(&right) == "source" && names() == 2, "{got}");
        let _ = fs::remove_file(&right);

        // Second file appears right after the second check without --force: L is placed, R fails,
        // message names both R and L, L stays new, R stays late, no .tmp left.
        let got = write_all_with(&pair, &[&source], false, |step, paths| {
            if step == Step::Checked {
                fs::write(&paths[1], "late_R").unwrap();
            }
        })
        .unwrap_err();
        assert!(
            got.contains("out_R.vag")
                && got.contains("out_L.vag")
                && got.contains("already written")
                && read(&left) == "new_L"
                && read(&right) == "late_R"
                && names() == 3,
            "{got}"
        );
        let _ = fs::remove_file(&left);
        let _ = fs::remove_file(&right);

        // Two outputs pointing to the same file (direct or hard link) are refused.
        let got = write_all(&[(&left, b"a"), (&left, b"b")], &[&source], true).unwrap_err();
        assert!(got.contains("are the same file") && !left.exists() && names() == 1, "{got}");

        fs::write(&left, "old").unwrap();
        fs::hard_link(&left, &right).unwrap();
        let got = write_all(&pair, &[&source], true).unwrap_err();
        assert!(got.contains("are the same file") && read(&left) == "old" && read(&right) == "old" && names() == 3, "{got}");

        let _ = fs::remove_dir_all(&dir);
    }

    #[cfg(unix)]
    #[test]
    fn an_output_has_the_rights_of_every_new_file() {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!("project-file-rights-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        fs::File::create(dir.join("usual")).unwrap();
        let mode = |name: &str| fs::metadata(dir.join(name)).unwrap().permissions().mode();
        for force in [false, true] {
            write(&dir.join("out"), b"new", &[], force).unwrap();
            assert_eq!(mode("out"), mode("usual"), "{:o} {:o}", mode("out"), mode("usual"));
        }
        let _ = fs::remove_dir_all(&dir);
    }
}
