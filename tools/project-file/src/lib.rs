//! Project files of the media tools.
//!
//! A project file holds what the user chose for one output: the input files, the
//! settings and the name of the output.  It is JSON and lies beside its sources:
//!
//! ```json
//! {"project": "pamf", "version": 1, "video": "film.h264", "sound": "tone.wav", "output": "film.pam"}
//! ```
//!
//! A file that is not completely understood is refused.  An entry that is ignored would
//! build something else than its writer wanted.

pub mod place;
pub mod replace;

use std::ffi::{OsStr, OsString};
use std::fmt;
use std::io::Read;
use std::path::{Component, Path, PathBuf};

use serde::de::{DeserializeSeed, Deserializer, Error, MapAccess, Visitor};
use serde::{Deserialize, Serialize};

/// The version of the format that this library knows.
pub const VERSION: u64 = 1;
/// No project is as long; a media file that was named by mistake is.
const LONGEST: u64 = 1 << 20;

/// The project of a PAMF.  The settings are the options of `pamftool create`.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct PamfProject {
    project: String,
    version: u64,
    #[serde(deserialize_with = "video")]
    pub video: String,
    #[serde(default, deserialize_with = "sound", skip_serializing_if = "Option::is_none")]
    pub sound: Option<String>,
    #[serde(deserialize_with = "output")]
    pub output: String,
    /// As it is written; the tool knows the rates.
    #[serde(default, deserialize_with = "frame_rate", skip_serializing_if = "Option::is_none")]
    pub frame_rate: Option<String>,
    #[serde(default, deserialize_with = "mux_rate", skip_serializing_if = "Option::is_none")]
    pub mux_rate: Option<u32>,
}

impl PamfProject {
    /// Express the disk paths relative to the new project file.
    pub fn new(file: &Path, video: &Path, sound: Option<&Path>, output: &Path) -> Result<Self, String> {
        let base = disk_path(file)?;
        let dir = folder(&base);
        Ok(Self {
            project: "pamf".into(),
            version: VERSION,
            output: relative(dir, output, false)?,
            video: relative(dir, video, true)?,
            sound: sound.map(|s| relative(dir, s, true)).transpose()?,
            frame_rate: None,
            mux_rate: None,
        })
    }

    pub fn read(file: &Path) -> Result<PamfProject, String> {
        Self::read_with_bytes(file).map(|(project, _)| project)
    }

    /// Keep the exact document, including its byte order mark and whitespace,
    /// so an editor can recognize outside changes before replacing it.
    pub fn read_with_bytes(file: &Path) -> Result<(Self, Vec<u8>), String> {
        read_project_with_bytes(file, Self::from_text)
    }

    fn from_text(file: &Path, text: &str) -> Result<Self, String> {
        let project: PamfProject = parse(text, "pamf")?;
        let inputs = [Some(&project.video), project.sound.as_ref()];
        check_output(file, &project.output, inputs.into_iter().flatten())?;
        Ok(project)
    }

    /// Save beside the sources. For Save As, also protect the original project.
    pub fn write(&self, file: &Path, protect: &[&Path], force: bool) -> Result<(), String> {
        self.write_with_bytes(file, protect, force).map(drop)
    }

    /// Return the bytes we wrote, so a later external edit cannot become the baseline.
    pub fn write_with_bytes(&self, file: &Path, protect: &[&Path], force: bool) -> Result<Vec<u8>, String> {
        let mut names = vec![self.video.as_str()];
        if let Some(sound) = &self.sound {
            names.push(sound.as_str());
        }
        write_project_bytes(self, file, &names, protect, force, Self::from_text)
    }
}

/// The loop setting of a VAG project.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(rename_all = "lowercase")]
pub enum VagLoop {
    /// No loop (`"loop": "none"`).
    None,
    /// Use the loop stored in the input WAV or AIFF (`"loop": "file"`).
    File,
    /// Loop the entire sound (`"loop": "whole"`).
    Whole,
    /// Explicit loop range in samples (`"loop": {"start": N, "end": N}`).
    #[serde(untagged)]
    Range { start: u64, end: u64 },
}

/// The project of a VAG sound.  The settings are the options of `vagconv encode`.
#[derive(Debug, Clone, PartialEq, Eq, Deserialize, Serialize)]
#[serde(deny_unknown_fields)]
pub struct VagProject {
    project: String,
    version: u64,
    #[serde(deserialize_with = "vag_input")]
    pub input: String,
    #[serde(deserialize_with = "vag_output")]
    pub output: String,
    #[serde(default, deserialize_with = "vag_name", skip_serializing_if = "Option::is_none")]
    pub name: Option<String>,
    #[serde(default, deserialize_with = "vag_rate", skip_serializing_if = "Option::is_none")]
    pub rate: Option<u32>,
    /// `None` when `"loop"` is omitted; `Some(VagLoop::None)` when `"loop": "none"` is given.
    #[serde(default, rename = "loop", deserialize_with = "vag_loop", skip_serializing_if = "Option::is_none")]
    pub loop_mode: Option<VagLoop>,
}

impl VagProject {
    /// Express the two disk paths relative to the new project file.
    pub fn new(file: &Path, input: &Path, output: &Path) -> Result<Self, String> {
        let base = disk_path(file)?;
        Ok(Self {
            project: "vag".into(),
            version: VERSION,
            output: relative(folder(&base), output, false)?,
            input: relative(folder(&base), input, true)?,
            name: None,
            rate: None,
            loop_mode: None,
        })
    }

    pub fn read(file: &Path) -> Result<VagProject, String> {
        Self::read_with_bytes(file).map(|(project, _)| project)
    }

    /// Keep the exact document, including its byte order mark and whitespace,
    /// so an editor can recognize outside changes before replacing it.
    pub fn read_with_bytes(file: &Path) -> Result<(Self, Vec<u8>), String> {
        read_project_with_bytes(file, Self::from_text)
    }

    fn from_text(file: &Path, text: &str) -> Result<Self, String> {
        let project: VagProject = parse(text, "vag")?;
        check_output(file, &project.output, [&project.input].into_iter())?;
        Ok(project)
    }

    /// Save beside the sources. For Save As, also protect the original project.
    pub fn write(&self, file: &Path, protect: &[&Path], force: bool) -> Result<(), String> {
        self.write_with_bytes(file, protect, force).map(drop)
    }

    /// Return the bytes we wrote, so a later external edit cannot become the baseline.
    pub fn write_with_bytes(&self, file: &Path, protect: &[&Path], force: bool) -> Result<Vec<u8>, String> {
        write_project_bytes(self, file, &[self.input.as_str()], protect, force, Self::from_text)
    }
}

fn read_project_with_bytes<T>(file: &Path, from_text: impl Fn(&Path, &str) -> Result<T, String>) -> Result<(T, Vec<u8>), String> {
    let bytes = read_bytes(file)?;
    Ok((from_text(file, text(&bytes)?)?, bytes))
}

fn write_project_bytes<T: Serialize + PartialEq>(
    project: &T,
    file: &Path,
    input_names: &[&str],
    protect: &[&Path],
    force: bool,
    from_text: impl Fn(&Path, &str) -> Result<T, String>,
) -> Result<Vec<u8>, String> {
    let mut text = serde_json::to_string_pretty(project).map_err(|e| e.to_string())?;
    text.push('\n');
    if text.len() as u64 > LONGEST {
        return Err("the project file has more than 1 MiB".into());
    }
    // Use the reader's rules before replacing a previous version.
    from_text(file, &text)?;
    let mut inputs = Vec::with_capacity(input_names.len());
    for name in input_names {
        inputs.push(input_path(file, name)?);
    }
    let mut sources: Vec<&Path> = inputs.iter().map(PathBuf::as_path).collect();
    sources.extend_from_slice(protect);
    place::write(file, text.as_bytes(), &sources, force)?;
    let (saved, bytes) = read_project_with_bytes(file, from_text)?;
    if &saved != project || bytes != text.as_bytes() {
        return Err(format!("{} changed while saving", file.display()));
    }
    Ok(bytes)
}

fn disk_path(file: &Path) -> Result<PathBuf, String> {
    let path = std::path::absolute(file).map_err(|e| e.to_string())?;
    // Use the spelling and drive prefix of the nearest existing directory.
    // Keep the final name, including when it is a link or does not exist yet.
    #[cfg(windows)]
    for parent in path.ancestors().skip(1) {
        if let Ok(real) = parent.canonicalize() {
            return Ok(real.join(path.strip_prefix(parent).unwrap()));
        }
    }
    Ok(path)
}

fn relative(base: &Path, target: &Path, input: bool) -> Result<String, String> {
    let path = disk_path(target)?;
    let common = base.components().zip(path.components()).take_while(|(a, b)| a == b).count();
    if common == 0 {
        return Err(format!("{} is on another drive and has no relative path", target.display()));
    }
    let mut parts = Vec::new();
    for part in base.components().skip(common) {
        // Going back through a symlink or a parent component need not lead to the same folder.
        if !matches!(part, Component::Normal(_)) {
            return Err(format!("cannot make {} relative to {}", target.display(), base.display()));
        }
        parts.push("..");
    }
    for part in path.components().skip(common) {
        parts.push(part.as_os_str().to_str().ok_or("a project path must be UTF-8")?);
    }
    let name = parts.join("/");
    check_path(&name, input).map_err(|e| format!("{name:?} {e}"))?;
    if input && parts.contains(&"..") {
        // A parent reached through a directory link can contain a different file of the same name.
        let source = path.canonicalize().map_err(|e| format!("cannot find source {}: {e}", path.display()))?;
        if base.join(&name).canonicalize().ok() != Some(source) {
            return Err(format!("{name:?} does not reach the source {}", path.display()));
        }
    }
    Ok(name)
}

/// What every project begins with, whatever else is in it.
#[derive(Deserialize)]
struct Head {
    #[serde(deserialize_with = "kind")]
    project: String,
    #[serde(deserialize_with = "version")]
    version: u64,
}

fn read_bytes(file: &Path) -> Result<Vec<u8>, String> {
    let mut data = Vec::new();
    let read = std::fs::File::open(file).and_then(|f| f.take(LONGEST + 1).read_to_end(&mut data));
    read.map_err(|e| format!("cannot read it: {e}"))?;
    if data.len() as u64 > LONGEST {
        return Err("it is no project file: it has more than 1 MiB".into());
    }
    Ok(data)
}

/// Compare the exact document an editor last read or wrote, including whitespace.
pub fn unchanged_on_disk(file: &Path, bytes: &[u8]) -> bool {
    read_bytes(file).is_ok_and(|now| now == bytes)
}

fn text(data: &[u8]) -> Result<&str, String> {
    // Some editors and shells on Windows put a byte order mark at the start.
    let text = data.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(data);
    std::str::from_utf8(text).map_err(|_| "it is not UTF-8 text; save it as UTF-8".into())
}

fn parse<'a, T: Deserialize<'a>>(text: &'a str, wanted: &str) -> Result<T, String> {
    // A list would be taken as the entries in their order.
    if !text.trim_start().starts_with('{') {
        return Err("it is no project file: it does not start with {".into());
    }
    // First the kind and the version: a newer file can have entries that are not known here.
    let head: Head = serde_json::from_str(text).map_err(|e| e.to_string())?;
    if head.project != wanted {
        return Err(format!("it is a project of the kind {:?}, not {wanted:?}", head.project));
    }
    match head.version {
        VERSION => serde_json::from_str(text).map_err(|e| e.to_string()),
        v if v > VERSION => Err(format!("it has version {v}, but this tool knows only version {VERSION}; use a newer SDK")),
        v => Err(format!("there is no version {v}; the first one is 1")),
    }
}

// ---- the entries: a wrong one is refused with its name, its line and its column ----

/// Takes a text, and says what belongs there when it finds something else.
struct Text(&'static str);

impl Visitor<'_> for Text {
    type Value = String;

    fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str(self.0)
    }

    fn visit_str<E: Error>(self, text: &str) -> Result<String, E> {
        Ok(text.to_owned())
    }
}

/// Takes a whole number from 0.
struct Number(&'static str);

impl Visitor<'_> for Number {
    type Value = u64;

    fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str(self.0)
    }

    fn visit_u64<E: Error>(self, number: u64) -> Result<u64, E> {
        Ok(number)
    }
}

fn kind<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    d.deserialize_str(Text("\"project\" as a text, such as \"pamf\""))
}

fn version<'de, D: Deserializer<'de>>(d: D) -> Result<u64, D::Error> {
    d.deserialize_u64(Number("\"version\" as a whole number"))
}

fn video<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    let path = d.deserialize_str(Text("\"video\" as a text, such as \"film.h264\""))?;
    checked("video", path, true)
}

fn sound<'de, D: Deserializer<'de>>(d: D) -> Result<Option<String>, D::Error> {
    let path = d.deserialize_str(Text("\"sound\" as a text, such as \"tone.wav\""))?;
    checked("sound", path, true).map(Some)
}

fn output<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    let path = d.deserialize_str(Text("\"output\" as a text, such as \"film.pam\""))?;
    checked("output", path, false)
}

fn frame_rate<'de, D: Deserializer<'de>>(d: D) -> Result<Option<String>, D::Error> {
    d.deserialize_str(Text("\"frame_rate\" as a text in quotes, such as \"29.97\"")).map(Some)
}

fn mux_rate<'de, D: Deserializer<'de>>(d: D) -> Result<Option<u32>, D::Error> {
    let rate = d.deserialize_u64(Number("\"mux_rate\" as a whole number without quotes, such as 120000"))?;
    u32::try_from(rate).map(Some).map_err(|_| D::Error::custom(format!("\"mux_rate\": {rate} is too large")))
}

fn vag_input<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    let path = d.deserialize_str(Text("\"input\" as a text, such as \"tone.wav\""))?;
    checked("input", path, true)
}

fn vag_output<'de, D: Deserializer<'de>>(d: D) -> Result<String, D::Error> {
    let path = d.deserialize_str(Text("\"output\" as a text, such as \"tone.vag\""))?;
    checked("output", path, false)
}

/// The VAG header has 16 bytes for the name; a longer one is refused, not cut.
const MAX_VAG_NAME: usize = 16;

fn vag_name<'de, D: Deserializer<'de>>(d: D) -> Result<Option<String>, D::Error> {
    let name = d.deserialize_str(Text("\"name\" as a text in quotes, up to 16 bytes"))?;
    if name.len() > MAX_VAG_NAME {
        return Err(D::Error::custom(format!(
            "\"name\": has {} bytes; the VAG header holds {MAX_VAG_NAME}",
            name.len()
        )));
    }
    if name.chars().any(char::is_control) {
        return Err(D::Error::custom("\"name\": has a control character"));
    }
    Ok(Some(name))
}

fn vag_rate<'de, D: Deserializer<'de>>(d: D) -> Result<Option<u32>, D::Error> {
    let rate = d.deserialize_u64(Number("\"rate\" as a whole number without quotes, such as 44100"))?;
    u32::try_from(rate).map(Some).map_err(|_| D::Error::custom(format!("\"rate\": {rate} is too large")))
}

impl<'de> DeserializeSeed<'de> for Number {
    type Value = u64;

    fn deserialize<D: Deserializer<'de>>(self, d: D) -> Result<u64, D::Error> {
        d.deserialize_u64(self)
    }
}

struct LoopVisitor;

impl<'de> Visitor<'de> for LoopVisitor {
    type Value = VagLoop;

    fn expecting(&self, f: &mut fmt::Formatter) -> fmt::Result {
        f.write_str("\"loop\" as \"none\", \"file\", \"whole\" or {\"start\": N, \"end\": N}")
    }

    fn visit_str<E: Error>(self, text: &str) -> Result<VagLoop, E> {
        match text {
            "none" => Ok(VagLoop::None),
            "file" => Ok(VagLoop::File),
            "whole" => Ok(VagLoop::Whole),
            other => Err(E::custom(format!("\"loop\": {other:?} is not \"none\", \"file\" or \"whole\""))),
        }
    }

    fn visit_map<A: MapAccess<'de>>(self, mut map: A) -> Result<VagLoop, A::Error> {
        let mut start: Option<u64> = None;
        let mut end: Option<u64> = None;
        while let Some(key) = map.next_key::<String>()? {
            match key.as_str() {
                "start" => {
                    if start.is_some() {
                        return Err(A::Error::custom("\"loop\": duplicate field `start`"));
                    }
                    start = Some(map.next_value_seed(Number("\"loop\": \"start\" as a whole number without quotes"))?);
                }
                "end" => {
                    if end.is_some() {
                        return Err(A::Error::custom("\"loop\": duplicate field `end`"));
                    }
                    end = Some(map.next_value_seed(Number("\"loop\": \"end\" as a whole number without quotes"))?);
                }
                other => return Err(A::Error::custom(format!("\"loop\": unknown field `{other}`, expected `start` or `end`"))),
            }
        }
        match (start, end) {
            (Some(start), Some(end)) => Ok(VagLoop::Range { start, end }),
            (None, None) => Err(A::Error::custom("\"loop\": range needs \"start\" and \"end\"")),
            (None, Some(_)) => Err(A::Error::custom("\"loop\": missing field `start`")),
            (Some(_), None) => Err(A::Error::custom("\"loop\": missing field `end`")),
        }
    }
}

fn vag_loop<'de, D: Deserializer<'de>>(d: D) -> Result<Option<VagLoop>, D::Error> {
    d.deserialize_any(LoopVisitor).map(Some)
}

fn checked<E: Error>(entry: &str, path: String, is_input: bool) -> Result<String, E> {
    match check_path(&path, is_input) {
        Ok(()) => Ok(path),
        Err(why) => Err(E::custom(format!("\"{entry}\": {path:?} {why}"))),
    }
}

// ---- paths ----

/// Whether a path means the same file on Windows and on Linux.  An output stays in its
/// folder, which can be the build folder of another program.
fn check_path(path: &str, is_input: bool) -> Result<(), String> {
    if path.contains('\\') {
        return Err("has a backslash; write / between folders, on Windows too".into());
    }
    if path.starts_with('/') || path.as_bytes().get(1) == Some(&b':') {
        return Err("is an absolute path; name the file from the folder of the project file".into());
    }
    let mut ends_with_name = false;
    for part in path.split('/') {
        ends_with_name = !matches!(part, "" | "." | "..");
        match part {
            "" => return Err("has an empty name".into()),
            ".." if !is_input => return Err("leaves the output folder; .. is only possible for inputs".into()),
            "." | ".." => continue,
            _ => {}
        }
        if let Some(c) = part.chars().find(|&c| c < ' ' || "<>:\"|?*".contains(c)) {
            return Err(format!("has the character {c:?}, which Windows does not allow in a name"));
        }
        if part.ends_with(['.', ' ']) {
            return Err("has a name that ends with a dot or a space, which Windows does not keep".into());
        }
        let stem = part.split('.').next().unwrap_or(part).trim_end().to_ascii_uppercase();
        let port = stem.strip_prefix("COM").or(stem.strip_prefix("LPT"));
        if matches!(&stem[..], "CON" | "PRN" | "AUX" | "NUL") || port.is_some_and(is_port) {
            return Err(format!("has the name {part}, which stands for a device on Windows"));
        }
    }
    if ends_with_name { Ok(()) } else { Err("names a folder, not a file".into()) }
}

/// One digit from 1 to 9.  Windows takes the raised 1, 2 and 3 for them too.
fn is_port(number: &str) -> bool {
    let mut digits = number.chars();
    matches!((digits.next(), digits.next()), (Some('1'..='9' | '\u{b9}' | '\u{b2}' | '\u{b3}'), None))
}

/// The path without what does not change it, in small letters: Windows does not tell
/// them from capitals.
fn plain(path: &str) -> String {
    path.split('/').filter(|part| *part != ".").collect::<Vec<_>>().join("/").to_lowercase()
}

fn check_output<'a>(file: &Path, output: &str, mut inputs: impl Iterator<Item = &'a String>) -> Result<(), String> {
    if inputs.any(|input| plain(input) == plain(output)) {
        return Err(format!("{output:?} is an input and the output"));
    }
    let name = file.file_name().map(|name| name.to_string_lossy().to_lowercase());
    if name.is_some_and(|name| name == plain(output)) {
        return Err(format!("the output {output:?} is the project file itself"));
    }
    Ok(())
}

fn folder(file: &Path) -> &Path {
    file.parent().unwrap_or(Path::new(""))
}

/// `name` below `root`.  A name that differs from the one on the disk only in capitals is
/// refused: on Windows it is the same file, on Linux another one.  What is not there yet
/// has no other spelling.
fn below(root: &Path, name: &str) -> Result<PathBuf, String> {
    let mut path = root.to_owned();
    for part in Path::new(name).components() {
        if let Component::Normal(part) = part {
            let here = if path.as_os_str().is_empty() { Path::new(".") } else { &path };
            if let Some(other) = other_spelling(here, part) {
                return Err(format!("{name:?}: {} is spelled {} on the disk; Linux tells capitals from small letters", part.to_string_lossy(), other.to_string_lossy()));
            }
        }
        path.push(part);
    }
    Ok(path)
}

/// The name in `folder` that differs from `part` only in capitals, when `part` itself is
/// not there.  Without the right to list the folder, using the file has to tell.
fn other_spelling(folder: &Path, part: &OsStr) -> Option<OsString> {
    let small = part.to_string_lossy().to_lowercase();
    let mut near = None;
    for entry in std::fs::read_dir(folder).ok()?.flatten() {
        let name = entry.file_name();
        if name == part {
            return None;
        }
        if near.is_none() && name.to_string_lossy().to_lowercase() == small {
            near = Some(name);
        }
    }
    near
}

/// Where the input `name` of the project `file` is.
pub fn input_path(file: &Path, name: &str) -> Result<PathBuf, String> {
    below(folder(file), name)
}

/// Where the output `name` of the project `file` goes: into `out_dir`, or beside the project.
pub fn output_path(file: &Path, out_dir: Option<&Path>, name: &str) -> Result<PathBuf, String> {
    // An editor can pass a new name typed after opening the project.
    check_path(name, false).map_err(|why| format!("\"output\": {name:?} {why}"))?;
    below(out_dir.unwrap_or(folder(file)), name)
}
