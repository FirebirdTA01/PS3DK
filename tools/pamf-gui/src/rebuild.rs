//! Put new streams into the packs of a PAMF that is there: the template.

use std::path::{Path, PathBuf};
use std::sync::Arc;

use pamftool::{begins_as_avc, check_ep_tables, mux_pamf, parse_pamf, StreamType};

use crate::input::{still, Input};
use crate::inspect::{Pamf, StreamInfo};
use crate::task::Task;

/// What the window says beside the sizes.
pub const SAME_SIZE_NOTE: &str = "A file of the same size can still be wrong: its pictures or sound frames must also be cut into packets as in the template.";

/// Something that stands in the way of the new file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Problem {
    /// The stream of the template, or `None` for the template itself.
    pub stream: Option<usize>,
    pub text: String,
}

/// A file for one of the streams.
#[derive(Debug)]
pub struct StreamFile {
    pub data: Vec<u8>,
    /// Found once, when the file is read.
    kind: Option<&'static str>,
}

impl StreamFile {
    pub fn read(data: Vec<u8>) -> StreamFile {
        StreamFile { kind: kind_of(&data), data }
    }
}

/// Make the new file, with the checks of `pamftool mux --like`, as long as it is
/// `wanted`.
pub fn rebuild(template: Arc<Pamf>, files: Vec<Arc<StreamFile>>, wanted: &dyn Fn() -> bool) -> Result<Vec<u8>, String> {
    let made = {
        let streams: Vec<&[u8]> = files.iter().map(|file| &file.data[..]).collect();
        mux_pamf(&template.data, &streams).map_err(|e| e.to_string())?
    };
    // They can be large, and the checks do not need them.
    drop((template, files));
    still(wanted)?;
    let file = parse_pamf(&made).map_err(|e| e.to_string())?;
    still(wanted)?;
    check_ep_tables(&file).map_err(|e| e.to_string())?;
    Ok(made)
}

/// The template and one file for each of its streams.
#[derive(Default)]
pub struct Rebuild {
    template: Input<Pamf>,
    /// The streams of the template keep their places; only the files move.
    files: Vec<Input<StreamFile>>,
    task: Task<Result<Vec<u8>, String>>,
    failed: Option<String>,
    made: Option<Vec<u8>>,
}

impl Rebuild {
    pub fn template(&self) -> &Input<Pamf> {
        &self.template
    }

    /// The files, one for each stream of the template.
    pub fn files(&self) -> &[Input<StreamFile>] {
        &self.files
    }

    fn changed(&mut self) {
        self.task.forget();
        self.failed = None;
        self.made = None;
    }

    pub fn close(&mut self) {
        self.changed();
        self.files.clear();
        self.template.clear();
    }

    /// Another template has other streams, so the files are chosen again.
    pub fn open(&mut self, path: PathBuf) {
        self.changed();
        self.files.clear();
        self.template.choose(path, |data, wanted| Pamf::read(data, wanted));
    }

    pub fn choose(&mut self, stream: usize, path: PathBuf) {
        if stream < self.files.len() {
            self.changed();
            self.files[stream].choose(path, |data, _| Ok(StreamFile::read(data)));
        }
    }

    pub fn remove(&mut self, stream: usize) {
        if stream < self.files.len() {
            self.changed();
            self.files[stream].clear();
        }
    }

    /// Give the file of one stream to the other and the other way round.
    pub fn swap(&mut self, a: usize, b: usize) {
        if a != b && a.max(b) < self.files.len() {
            self.changed();
            self.files.swap(a, b);
        }
    }

    /// Whether `output` is the template or one of the files, see [`Input::is_at`].
    pub fn is_input(&self, output: &Path) -> bool {
        self.template.is_at(output) || self.files.iter().any(|file| file.is_at(output))
    }

    /// What is wrong.  A file that is not chosen or still being read is no problem,
    /// see [`Self::is_ready`].
    pub fn problems(&self) -> Vec<Problem> {
        let whole = |text: &str| Problem { stream: None, text: text.into() };
        let mut all: Vec<Problem> = self.template.refusal().map(whole).into_iter().collect();
        if let Some(template) = self.template.ready() {
            for (i, (stream, file)) in template.streams.iter().zip(&self.files).enumerate() {
                let wrong = file.refusal().map(String::from).or_else(|| mismatch(stream, name(file.path()?), file.ready()?));
                all.extend(wrong.map(|text| Problem { stream: Some(i), text }));
            }
        }
        all.extend(self.failed.as_deref().map(whole));
        all
    }

    /// The streams that have no file yet.
    pub fn missing(&self) -> Vec<usize> {
        (0..self.files.len()).filter(|&i| self.files[i].path().is_none()).collect()
    }

    pub fn is_ready(&self) -> bool {
        let files = !self.files.is_empty() && self.files.iter().all(|file| file.ready().is_some());
        self.template.ready().is_some() && files && !self.is_making() && self.problems().is_empty()
    }

    /// Make the file in memory, as `pamftool mux --like` does.  Nothing is written.
    pub fn make(&mut self) {
        let Some(template) = self.template.ready().cloned().filter(|_| self.is_ready()) else { return };
        let files: Vec<_> = self.files.iter().filter_map(|file| file.ready().cloned()).collect();
        self.changed();
        self.task.start(move |wanted| rebuild(template, files, wanted));
    }

    pub fn is_making(&self) -> bool {
        self.task.is_running()
    }

    /// The finished file, once, for writing.
    pub fn take_made(&mut self) -> Option<Vec<u8>> {
        self.made.take()
    }

    /// Take what the background work has finished.  Call it in every frame.
    pub fn poll(&mut self) {
        if self.template.poll() {
            let streams = self.template.ready().map_or(0, |template| template.streams.len());
            self.files = (0..streams).map(|_| Input::default()).collect();
        }
        for file in &mut self.files {
            file.poll();
        }
        match self.task.poll() {
            None => {}
            Some(Some(Ok(file))) => self.made = Some(file),
            Some(Some(Err(e))) => self.failed = Some(e),
            Some(None) => self.failed = Some("making the file has stopped".into()),
        }
    }

    pub fn is_busy(&self) -> bool {
        self.template.is_reading() || self.files.iter().any(Input::is_reading) || self.is_making()
    }
}

fn name(path: &Path) -> String {
    path.file_name().unwrap_or(path.as_os_str()).to_string_lossy().into_owned()
}

/// Why the file cannot take the place of the stream.
fn mismatch(stream: &StreamInfo, name: String, file: &StreamFile) -> Option<String> {
    let slot = format!("{} ({})", stream.file_name, stream.kind);
    // Without a mark any bytes can be right, so only what is surely something else
    // is refused.  What begins as the stream of the template is never refused.
    let fits = file.kind == Some(stream.kind) || file.kind.is_none() && !stream.is_video;
    if !fits && !file.data.starts_with(&stream.head) {
        let found = file.kind.map_or("cannot be read as one".into(), |kind| format!("is {kind}"));
        return Some(format!("{slot} needs a stream of its kind, but {name} {found}."));
    }
    let have = file.data.len() as u64;
    let (more, word) = if have > stream.size { (have - stream.size, "too many") } else { (stream.size - have, "missing") };
    (more > 0).then(|| format!("{slot} needs exactly {} bytes, but {name} has {have}: {more} {word}.", stream.size))
}

/// The kind of a file, when it begins with a header that can be read.  Raw sound has
/// none, and it can begin with any bytes, also with those that a header begins with.
fn kind_of(data: &[u8]) -> Option<&'static str> {
    if is_wav(data) {
        Some("a WAV file")
    } else if begins_as_avc(data) {
        Some(StreamType::Avc.name())
    } else if begins_as_mpeg2(data) {
        Some(StreamType::M2v.name())
    } else {
        None
    }
}

/// RIFF, WAVE and a whole format chunk before the end that RIFF names.
fn is_wav(data: &[u8]) -> bool {
    let size_at = |at: usize| data.get(at..at + 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]) as usize);
    let Some(riff) = size_at(4) else { return false };
    if !data.starts_with(b"RIFF") || data.get(8..12) != Some(b"WAVE") {
        return false;
    }
    // A program that writes into a pipe does not know the size: 0, or more than is there.
    let end = if riff == 0 { data.len() } else { riff.saturating_add(8).min(data.len()) };
    let mut at = 12;
    while end.saturating_sub(at) >= 8 {
        let Some(size) = size_at(at + 4).filter(|&size| size <= end - at - 8) else { return false };
        if data[at..].starts_with(b"fmt ") {
            return size >= 16;
        }
        // Chunks begin at even places.
        at += 8 + size + size % 2;
    }
    false
}

/// A sequence header with possible values and the whole sequence extension that MPEG-2
/// has behind it.
fn begins_as_mpeg2(data: &[u8]) -> bool {
    let zeros = data.iter().take_while(|&&b| b == 0).count();
    let Some(header) = data[zeros..].strip_prefix(&[1, 0xB3]).filter(|h| zeros >= 2 && h.len() >= 8) else { return false };
    let (width, height) = (u16::from(header[0]) << 4 | u16::from(header[1] >> 4), u16::from(header[1] & 15) << 8 | u16::from(header[2]));
    let (aspect, rate, marker) = (header[3] >> 4, header[3] & 15, header[6] >> 5 & 1);
    // Each of the two tables of 64 bytes is there when the bit before it is set.
    let mut end = 8;
    if header[7] >> 1 & 1 == 1 {
        end += 64;
    }
    match header.get(end - 1) {
        Some(last) if last & 1 == 1 => end += 64,
        Some(_) => {}
        None => return false,
    }
    let Some(behind) = header.get(end..) else { return false };
    let zeros = behind.iter().take_while(|&&b| b == 0).count();
    let Some(extension) = behind[zeros..].strip_prefix(&[1, 0xB5]).filter(|e| zeros >= 2 && e.len() >= 6) else { return false };
    // Its number, the chroma format, of which 0 is reserved, and the marker bit.
    let extension = extension[0] >> 4 == 1 && extension[1] >> 1 & 3 != 0 && extension[3] & 1 == 1;
    width > 0 && height > 0 && (1..=4).contains(&aspect) && (1..=8).contains(&rate) && marker == 1 && extension
}
