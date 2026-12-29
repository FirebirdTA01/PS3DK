//! Writing the finished files: all of them or none.

use std::fs::{self, File, OpenOptions};
use std::io::{self, Write};
use std::path::{Path, PathBuf};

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

/// Whether something is at `path`, also a link that leads nowhere.
pub fn exists(path: &Path) -> bool {
    fs::symlink_metadata(path).is_ok()
}

/// Tells one file from another at the same path.  A file keeps it when it is
/// renamed.
#[derive(Debug, Clone)]
struct FileId {
    disk: u64,
    number: u64,
    len: u64,
    written: (i64, i64),
    /// Linux gives the number of a removed file to the next new one, but not
    /// while the removed one is open.  On Windows the number has a use count,
    /// and an open file could not be replaced everywhere.
    #[cfg(unix)]
    open: std::sync::Arc<std::sync::Mutex<Option<File>>>,
}

impl FileId {
    /// Close the file, just before the export itself renames or removes it: on
    /// some network disks an open file is not found under its new name.
    fn release(&self) {
        #[cfg(unix)]
        if let Ok(mut open) = self.open.lock() {
            *open = None;
        }
    }
}

impl PartialEq for FileId {
    fn eq(&self, other: &FileId) -> bool {
        (self.disk, self.number, self.len, self.written) == (other.disk, other.number, other.len, other.written)
    }
}

impl Eq for FileId {}

#[cfg(unix)]
fn unix_id(m: &fs::Metadata, open: Option<File>) -> FileId {
    use std::os::unix::fs::MetadataExt;
    let open = std::sync::Mutex::new(open).into();
    FileId { disk: m.dev(), number: m.ino(), len: m.len(), written: (m.mtime(), m.mtime_nsec()), open }
}

/// The id of an open file.  It stays open where that is needed.
#[cfg(unix)]
fn id_of(file: File) -> io::Result<FileId> {
    Ok(unix_id(&file.metadata()?, Some(file)))
}

#[cfg(windows)]
fn id_of(file: File) -> io::Result<FileId> {
    let i = winapi_util::file::information(&file)?;
    let written = i.last_write_time().unwrap_or(0) as i64;
    Ok(FileId { disk: i.volume_serial_number(), number: i.file_index(), len: i.file_size(), written: (written, 0) })
}

/// The file at `path`, `None` when the place is empty.  Anything but a regular
/// file is an error.  On Linux it need not be readable; it is not held open.
fn look(path: &Path) -> io::Result<Option<FileId>> {
    let meta = match fs::symlink_metadata(path) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
        other => other?,
    };
    if !meta.is_file() {
        return Err(io::Error::other("it is not a regular file"));
    }
    #[cfg(unix)]
    return Ok(Some(unix_id(&meta, None)));
    #[cfg(windows)]
    return id_of(File::open(path)?).map(Some);
}

/// [`look`], and hold the file.  One that cannot be read is an error.
fn look_and_hold(path: &Path) -> io::Result<Option<FileId>> {
    match look(path)? {
        None => Ok(None),
        Some(_) => id_of(File::open(path)?).map(Some),
    }
}

/// Hold the file at `path` again after a rename, if it is the one with this id.
/// When reading is refused (for example under `umask 0444`), open write-only
/// without creating or truncating, and prove the opened file is ours by its id.
fn hold_again(path: &Path, id: &FileId) -> FileId {
    let file = match look(path) {
        Ok(Some(meta_id)) if meta_id == *id => File::open(path).or_else(|e| {
            if e.kind() == io::ErrorKind::PermissionDenied {
                OpenOptions::new().write(true).create(false).truncate(false).open(path)
            } else {
                Err(e)
            }
        }),
        _ => return id.clone(),
    };
    match file.and_then(|file| {
        if !file.metadata()?.is_file() {
            return Err(io::Error::other("it is not a regular file"));
        }
        id_of(file)
    }) {
        Ok(now) if now == *id => now,
        _ => id.clone(),
    }
}

/// A file that is in the way of an export, as it was when the user was asked.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Existing {
    pub path: PathBuf,
    id: FileId,
}

impl Existing {
    pub(crate) fn check_again(&self) -> Result<(), String> {
        check_replace(&self.path, std::slice::from_ref(self)).map(drop)
    }
}

/// Those of `paths` that exist.
pub fn existing(paths: &[PathBuf]) -> Result<Vec<Existing>, String> {
    let mut found = Vec::new();
    for path in paths {
        if let Some(id) = look_and_hold(path).map_err(|e| cannot("replace", path, e))? {
            found.push(Existing { path: path.clone(), id });
        }
    }
    Ok(found)
}

/// Whether what is at `path` now may be replaced: nothing, or the very file
/// that the user was asked about.
fn check_replace(path: &Path, replace: &[Existing]) -> Result<Option<FileId>, String> {
    let now = look_and_hold(path).map_err(|e| cannot("replace", path, e))?;
    match (&now, replace.iter().find(|e| e.path == path)) {
        (None, _) => Ok(None),
        (Some(_), None) => Err(format!("{} exists already", path.display())),
        (Some(id), Some(asked)) if *id == asked.id => {
            asked.id.release();
            Ok(now)
        }
        _ => Err(format!("{} is not the file any more that was to be replaced", path.display())),
    }
}

/// Write all `files`.  A path that exists is replaced only when it still is the
/// file in `replace`.  When any step fails, the old files are put back and no
/// new one is left.  A file that someone else has put there in the meantime is
/// not touched; the message then names the copy of the old file.
pub fn write_files(files: &[(PathBuf, Vec<u8>)], replace: &[Existing]) -> Result<(), String> {
    write_files_with(files, replace, &mut write_synced, &mut |from, to| fs::rename(from, to))
}

/// Write the finished copy at a path through its open file, down to the disk.
pub fn write_synced(_path: &Path, file: &mut File, bytes: &[u8]) -> io::Result<()> {
    file.write_all(bytes)?;
    file.sync_all()
}

/// One file on its way: its finished copy, and what was in its place.
struct Step<'a> {
    target: &'a Path,
    new: PathBuf,
    new_id: Option<FileId>,
    old: Option<PathBuf>,
    /// `None` when something else than a file was moved.
    old_id: Option<FileId>,
    /// The file of ours that is at the target: first an empty one that holds
    /// the place, then the finished one.
    placed: Option<FileId>,
    done: bool,
}

/// [`write_files`] with the writing and the rename as parameters, so that tests
/// can make any one of them fail and change files meanwhile.
pub fn write_files_with(
    files: &[(PathBuf, Vec<u8>)],
    replace: &[Existing],
    write: &mut dyn FnMut(&Path, &mut File, &[u8]) -> io::Result<()>,
    rename: &mut dyn FnMut(&Path, &Path) -> io::Result<()>,
) -> Result<(), String> {
    // Held until the old file is moved or everything is over.
    let mut confirmed = Vec::new();
    for (path, _) in files {
        confirmed.push(check_replace(path, replace)?);
    }
    let mut steps: Vec<Step> = Vec::new();
    let result: Result<(), String> = (|| {
        // Everything is on the disk before the first old file is touched.
        for (path, bytes) in files {
            let new = side_path(path, "new");
            let mut file = OpenOptions::new().write(true).create_new(true).open(&new).map_err(|e| cannot("write", &new, e))?;
            steps.push(Step { target: path, new: new.clone(), new_id: None, old: None, old_id: None, placed: None, done: false });
            let written = write(&new, &mut file, bytes);
            // From the open file, because another one can be at the path by now.
            // Also after an error, so that a part of a file can be removed.
            let id = id_of(file).ok().map(|id| id_after_close(&new, id));
            steps.last_mut().expect("just added").new_id = id.clone();
            written.map_err(|e| cannot("write", &new, e))?;
            check_at(&new, &id, "while it was written")?;
        }
        for (step, confirmed) in steps.iter_mut().zip(&confirmed) {
            if let Some(asked) = check_replace(step.target, replace)? {
                let old = side_path(step.target, "old");
                asked.release();
                confirmed.iter().for_each(FileId::release);
                rename(step.target, &old).map_err(|e| cannot("replace", step.target, e))?;
                // Whatever was moved goes back when it is not that file.
                let moved = look(&old);
                step.old_id = moved.as_ref().ok().cloned().flatten();
                step.old = Some(old);
                if moved.map_err(|e| cannot("replace", step.target, e))?.as_ref() != Some(&asked) {
                    return Err(format!("{} changed while it was replaced", step.target.display()));
                }
                step.old_id = step.old.as_ref().map(|old| hold_again(old, &asked));
            }
            step.placed = Some(hold(step.target).map_err(|e| cannot("write", step.target, e))?);
            check_at(&step.new, &step.new_id, "before it was put in place")?;
            check_at(step.target, &step.placed, "before it was written")?;
            step.new_id.iter().chain(&step.placed).for_each(FileId::release);
            rename(&step.new, step.target).map_err(|e| cannot("write", step.target, e))?;
            step.done = true;
            step.placed = step.new_id.as_ref().map(|id| hold_again(step.target, id));
        }
        // The old files are given up only when every new one is in its place.
        for step in &steps {
            check_at(step.target, &step.new_id, "while the export was finished")?;
        }
        Ok(())
    })();
    let Err(mut message) = result else {
        for step in &steps {
            // The new files are complete; a copy that stays behind is no failure.
            if let Some(old) = step.old.as_ref().filter(|old| is_at(old, &step.old_id)) {
                step.old_id.iter().for_each(FileId::release);
                let _ = fs::remove_file(old);
            }
        }
        return Ok(());
    };
    for step in steps.iter().rev() {
        if !step.done && is_at(&step.new, &step.new_id) {
            step.new_id.iter().for_each(FileId::release);
            let _ = fs::remove_file(&step.new);
        }
        if step.placed.is_some() && exists(step.target) {
            if !is_at(step.target, &step.placed) {
                message.push_str(&format!("; another file is at {} now and was left alone", step.target.display()));
            } else {
                step.placed.iter().for_each(FileId::release);
                if let Err(e) = fs::remove_file(step.target) {
                    message.push_str(&format!("; the new {} could not be removed ({e})", step.target.display()));
                }
            }
        }
        if let Some(old) = &step.old {
            // Without an id it is a folder that was moved just now; it goes back.
            if step.old_id.is_some() && !is_at(old, &step.old_id) {
                message.push_str(&format!(
                    "; the old {} could not be put back, because its copy {} is not the same file any more",
                    step.target.display(),
                    old.display()
                ));
                continue;
            }
            step.old_id.iter().for_each(FileId::release);
            let back = if exists(step.target) { Err(io::ErrorKind::AlreadyExists.into()) } else { rename(old, step.target) };
            if let Err(e) = back {
                message.push_str(&format!("; the old {} could not be put back ({e}) and is now {}", step.target.display(), old.display()));
            }
        }
    }
    Err(message)
}

/// Windows can set the time of a file once more when it is closed.  Everything
/// else must still be the same.
#[cfg(windows)]
fn id_after_close(path: &Path, id: FileId) -> FileId {
    match look(path) {
        Ok(Some(now)) if (now.disk, now.number, now.len) == (id.disk, id.number, id.len) => now,
        _ => id,
    }
}

/// The file is still open here.
#[cfg(unix)]
fn id_after_close(_path: &Path, id: FileId) -> FileId {
    id
}

/// Whether the file at `path` is the one with this id.
fn is_at(path: &Path, id: &Option<FileId>) -> bool {
    check_at(path, id, "").is_ok()
}

/// [`is_at`], with the reason when it is not.
fn check_at(path: &Path, id: &Option<FileId>, when: &str) -> Result<(), String> {
    let now = look(path).map_err(|e| cannot("check", path, e))?;
    if id.is_some() && now == *id {
        return Ok(());
    }
    Err(format!("{} changed {when}", path.display()))
}

/// Take an empty place with an empty file.  Fails when someone else was faster.
fn hold(path: &Path) -> io::Result<FileId> {
    let file = OpenOptions::new().write(true).create_new(true).open(path)?;
    id_of(file).inspect_err(|_| {
        let _ = fs::remove_file(path);
    })
}

fn cannot(what: &str, path: &Path, e: io::Error) -> String {
    format!("cannot {what} {}: {e}", path.display())
}

/// A free name beside `path`, on the same disk.
fn side_path(path: &Path, what: &str) -> PathBuf {
    let name = path.file_name().unwrap_or_default().to_string_lossy();
    (0..)
        .map(|n| path.with_file_name(format!(".{name}.{}-{n}.{what}", std::process::id())))
        .find(|p| !exists(p))
        .expect("there is always another number")
}
