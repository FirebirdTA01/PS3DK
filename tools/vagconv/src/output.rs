//! Writing the outputs without ever touching the file that they are made from.

use std::fs::{self, OpenOptions};
use std::io::{self, Write};
use std::path::{Path, PathBuf};

/// Write all `files`, made from `input`.  Everything is checked before the first byte is
/// written.  The data goes into new files beside the outputs; each file takes its place when
/// it is complete, so if the second rename of a stereo pair fails, the left file is already
/// the new one.
pub fn write(files: &[(&Path, &[u8])], input: &Path) -> Result<(), String> {
    let paths: Vec<&Path> = files.iter().map(|file| file.0).collect();
    let places = check(&paths, input)?;
    let mut finished = Vec::new();
    for ((shown, data), place) in files.iter().zip(&places) {
        let failed = |e: io::Error| format!("cannot write {}: {e}", shown.display());
        match place {
            Place::File(path) => finished.push((Temporary::write(path, data).map_err(failed)?, path, shown)),
            Place::Device => fs::write(shown, data).map_err(failed)?,
        }
    }
    for (file, path, shown) in finished {
        file.put(path).map_err(|e| format!("cannot write {}: {e}", shown.display()))?;
    }
    Ok(())
}

enum Place {
    /// A file, or a free name.  A link has been followed.
    File(PathBuf),
    /// Something that is written as it is, such as /dev/stdout.
    Device,
}

fn check(outputs: &[&Path], input: &Path) -> Result<Vec<Place>, String> {
    let mut places = Vec::new();
    for (n, output) in outputs.iter().enumerate() {
        let place = place(output)?;
        if let Place::File(path) = &place {
            // Only a regular file can be the input; opening a pipe again could wait for ever.
            if path.exists() && fs::metadata(input).map_err(|e| unknown(output, input, e))?.is_file() && same(output, input)? {
                return Err(format!("{} is the input and the output: it is the same file as {}", output.display(), input.display()));
            }
            for other in &outputs[..n] {
                if output == other || path.exists() && other.exists() && same(output, other)? {
                    return Err(format!("the two outputs {} and {} are the same file", other.display(), output.display()));
                }
            }
        }
        places.push(place);
    }
    Ok(places)
}

fn unknown(a: &Path, b: &Path, e: io::Error) -> String {
    format!("cannot tell whether {} is {}: {e}", a.display(), b.display())
}

fn same(a: &Path, b: &Path) -> Result<bool, String> {
    same_file::is_same_file(a, b).map_err(|e| unknown(a, b, e))
}

/// Refuse a path spelling that names a folder (`new/`, `new/.`, `.`, `..`, empty),
/// before `Path` or stereo naming drops the trailing component.
pub fn check_file_name(output: &Path) -> Result<(), String> {
    // Path drops the end of "new/" and "new/.", and a file "new" would be made.
    let last = output.as_os_str().as_encoded_bytes().rsplit(|&b| std::path::is_separator(b.into())).next();
    if matches!(last, None | Some(b"" | b"." | b"..")) {
        return Err(format!("cannot write {}: it names a folder, not a file", output.display()));
    }
    Ok(())
}

fn place(output: &Path) -> Result<Place, String> {
    let failed = |e: io::Error| format!("cannot write {}: {e}", output.display());
    check_file_name(output)?;
    match fs::metadata(output) {
        Ok(m) if m.is_dir() => Err(format!("cannot write {}: it is a folder", output.display())),
        Ok(m) if m.is_file() && m.permissions().readonly() => Err(format!("cannot write {}: it is write-protected", output.display())),
        Ok(m) if m.is_file() => fs::canonicalize(output).map(Place::File).map_err(failed),
        Ok(_) => Ok(Place::Device),
        Err(e) if e.kind() != io::ErrorKind::NotFound => Err(failed(e)),
        Err(_) if fs::symlink_metadata(output).is_ok() => Err(format!("cannot write {}: it is a link that leads nowhere", output.display())),
        Err(_) => Ok(Place::File(output.to_owned())),
    }
}

/// A finished file that waits for its place, and is removed when it does not get it.
struct Temporary(Option<PathBuf>);

impl Temporary {
    fn write(place: &Path, data: &[u8]) -> io::Result<Temporary> {
        let mut name = place.file_name().unwrap_or_default().to_owned();
        name.push(format!(".{}.tmp", std::process::id()));
        let path = place.with_file_name(name);
        let mut file = OpenOptions::new().write(true).create_new(true).open(&path)?;
        let made = Temporary(Some(path));
        file.write_all(data)?;
        // The rights of an old file are kept, as when it was written into.
        if let Ok(old) = fs::metadata(place) {
            file.set_permissions(old.permissions())?;
        }
        file.sync_all()?;
        Ok(made)
    }

    fn put(mut self, place: &Path) -> io::Result<()> {
        if let Some(path) = &self.0 {
            fs::rename(path, place)?;
        }
        self.0 = None;
        Ok(())
    }
}

impl Drop for Temporary {
    fn drop(&mut self) {
        if let Some(path) = &self.0 {
            let _ = fs::remove_file(path);
        }
    }
}
