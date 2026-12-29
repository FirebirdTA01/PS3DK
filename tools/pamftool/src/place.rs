//! Putting an output in its place, without ever touching a file that it is made from.

use std::fs;
use std::io::{self, Write};
use std::path::Path;

/// Whether an output may be written at `path`: the place is free, or a regular file is
/// there and `force` is given.  The messages name it as `shown`.
pub fn may_write(path: &Path, shown: &Path, force: bool) -> Result<(), String> {
    // Path drops the end of "new/" and "new/.", and a file "new" would be made.
    let last = shown.as_os_str().as_encoded_bytes().rsplit(|&b| std::path::is_separator(b.into())).next();
    if matches!(last, None | Some(b"" | b"." | b"..")) {
        return Err(format!("{} names a folder, not a file", shown.display()));
    }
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
    write_with(path, data, sources, force, |_, _| {})
}

/// Where a test can step in.
#[derive(Clone, Copy, PartialEq)]
enum Step {
    /// The data is complete under its other name.
    Written,
    /// The last check was good.
    Checked,
}

fn write_with(shown: &Path, data: &[u8], sources: &[&Path], force: bool, at: impl Fn(Step, &Path)) -> Result<(), String> {
    let failed = |e: io::Error| match e.kind() {
        io::ErrorKind::AlreadyExists => format!("{} exists; pass --force to overwrite it", shown.display()),
        _ => format!("cannot write {}: {e}", shown.display()),
    };
    let name = shown.file_name().ok_or_else(|| format!("{} names no file", shown.display()))?;
    let folder = shown.parent().filter(|folder| !folder.as_os_str().is_empty()).unwrap_or(Path::new("."));
    // The real folder: a path like "in/new/.." can mean another one than at the first
    // check, which was made before "new" was there.
    let folder = fs::canonicalize(folder).map_err(failed)?;
    let path = folder.join(name);
    check(&path, shown, sources, force)?;

    let mut builder = tempfile::Builder::new();
    builder.prefix(".pamftool-").suffix(".tmp");
    // The rights of every new file; without this only the owner could read it.
    #[cfg(unix)]
    builder.permissions(std::os::unix::fs::PermissionsExt::from_mode(0o666));
    // It is removed when it is dropped before it has its place.
    let mut file = builder.tempfile_in(&folder).map_err(failed)?;
    file.write_all(data).and_then(|()| file.as_file().sync_all()).map_err(failed)?;
    at(Step::Written, &path);
    check(&path, shown, sources, force)?;
    at(Step::Checked, &path);
    // Without force a file that has just appeared must stay: this call never replaces one.
    let placed = if force { file.persist(&path) } else { file.persist_noclobber(&path) };
    placed.map(|_| ()).map_err(|e| failed(e.error))
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Something else changes the place while the file is written.
    #[test]
    fn a_file_that_appears_late_is_kept() {
        let dir = std::env::temp_dir().join(format!("pamftool-place-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let (source, out) = (dir.join("source"), dir.join("out"));
        fs::write(&source, "source").unwrap();
        let read = |path: &Path| fs::read_to_string(path).unwrap();
        let names = || fs::read_dir(&dir).unwrap().count();
        let write = |force: bool, at: Step, act: &dyn Fn(&Path)| {
            let _ = fs::remove_file(&out);
            write_with(&out, b"new", &[&source], force, |step, path| if step == at { act(path) })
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

    #[cfg(unix)]
    #[test]
    fn an_output_has_the_rights_of_every_new_file() {
        use std::os::unix::fs::PermissionsExt;
        let dir = std::env::temp_dir().join(format!("pamftool-rights-{}", std::process::id()));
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
