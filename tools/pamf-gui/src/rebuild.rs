//! Put new streams into the packs of a PAMF that is there: the template.

use std::path::{Path, PathBuf};

use pamftool::{check_ep_tables, mux_pamf, parse_pamf};

use crate::input::Input;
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

/// The template and one file for each of its streams.
#[derive(Default)]
pub struct Rebuild {
    template: Input<Pamf>,
    /// The streams of the template keep their places; only the files move.
    files: Vec<Input<Vec<u8>>>,
    task: Task<Result<Vec<u8>, String>>,
    failed: Option<String>,
    made: Option<Vec<u8>>,
}

impl Rebuild {
    pub fn template(&self) -> &Input<Pamf> {
        &self.template
    }

    /// The files, one for each stream of the template.
    pub fn files(&self) -> &[Input<Vec<u8>>] {
        &self.files
    }

    fn changed(&mut self) {
        self.task.forget();
        self.failed = None;
        self.made = None;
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
            self.files[stream].choose(path, |data, _| Ok(data));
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
        self.task.start(move |_| {
            let files: Vec<&[u8]> = files.iter().map(|file| &file[..]).collect();
            let made = mux_pamf(&template.data, &files).map_err(|e| e.to_string())?;
            check_ep_tables(&parse_pamf(&made).map_err(|e| e.to_string())?).map_err(|e| e.to_string())?;
            Ok(made)
        });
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
fn mismatch(stream: &StreamInfo, name: String, data: &[u8]) -> Option<String> {
    let slot = format!("{} ({})", stream.file_name, stream.kind);
    let found = kind_of(data);
    if stream.is_video && found != Some(stream.kind) || found.is_some_and(|kind| kind != stream.kind) {
        let found = found.map_or("does not begin like one".into(), |kind| format!("is {kind}"));
        return Some(format!("{slot} needs a stream of its kind, but {name} {found}."));
    }
    let have = data.len() as u64;
    let (more, word) = if have > stream.size { (have - stream.size, "too many") } else { (stream.size - have, "missing") };
    (more > 0).then(|| format!("{slot} needs exactly {} bytes, but {name} has {have}: {more} {word}.", stream.size))
}

/// The kind of a file whose beginning cannot be mistaken.  Raw sound has no mark.
fn kind_of(data: &[u8]) -> Option<&'static str> {
    if data.starts_with(b"RIFF") {
        return Some("a WAV file");
    }
    // A start code may have one more zero in front.
    let unit = data.strip_prefix(&[0]).filter(|rest| rest.starts_with(&[0, 0, 1])).unwrap_or(data);
    match unit.strip_prefix(&[0, 0, 1])?.first()? {
        0xB3 => Some(pamftool::StreamType::M2v.name()),
        // An access unit delimiter or a sequence parameter set.
        byte if byte & 0x80 == 0 && matches!(byte & 0x1F, 9 | 7) => Some(pamftool::StreamType::Avc.name()),
        _ => None,
    }
}
