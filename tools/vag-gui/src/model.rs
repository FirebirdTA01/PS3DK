//! Everything the window can do, without the window.

use std::ops::Range;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver, TryRecvError};
use std::sync::Arc;
use std::time::{Duration, Instant};

use ps3dk_ui::wave::{LoopEdge, Play};

use crate::audio::{Output, Playing, Source};
use crate::export::{existing, output_paths, write_files, Existing};
use crate::sound::{check_loop, check_name, encode, last_loop_end, LoopError, Sound};

const BLOCK: u64 = vagconv::VAG_SAMPLES_PER_BLOCK as u64;
/// The device still plays its last buffers when the source has ended.
const TAIL: Duration = Duration::from_millis(400);

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Mode {
    /// The opened WAV file.
    Source,
    /// The selected samples as they are, or everything from the cursor on.
    Selection,
    /// The encoded sound from its start, on through the loop.
    Encoded,
    /// The encoded sound from one second before the loop end, on through the
    /// loop.
    Loop,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Level {
    Info,
    Good,
    Bad,
}

/// The settings that an encoded sound was made with.
type Key = (String, Option<(u64, u64)>);
type Encoded = Arc<Vec<Vec<u8>>>;

/// What to do when the encoder is done.
#[derive(Debug, Clone)]
enum Then {
    Play(Mode),
    Export { paths: Vec<PathBuf>, replace: Vec<Existing> },
}

struct Job {
    key: Key,
    then: Then,
    result: Receiver<Result<Encoded, String>>,
}

struct Preview {
    mode: Mode,
    playing: Playing,
    /// The status that its start has set.
    note: String,
    ended: Option<Instant>,
}

pub struct Model {
    pub sound: Option<Sound>,
    pub name: String,
    pub loop_on: bool,
    pub loop_start: String,
    pub loop_end: String,
    /// The selected samples.  An empty range is the cursor.
    pub selection: Range<usize>,
    pub folder: PathBuf,
    /// The file name of the export without its extension.
    pub stem: String,
    pub status: (Level, String),
    /// The existing files that an export would replace; the window asks.
    pub confirm: Option<Vec<Existing>>,
    /// Exports that failed.  They stay until the user dismisses them, because
    /// they can name the only copy of an old file.
    pub export_errors: Vec<String>,
    output: Box<dyn Output>,
    preview: Option<Preview>,
    /// How many previews were started.
    runs: u64,
    encoded: Option<(Key, Encoded)>,
    job: Option<Job>,
}

impl Model {
    pub fn new(output: Box<dyn Output>) -> Model {
        Model {
            sound: None,
            name: String::new(),
            loop_on: false,
            loop_start: String::new(),
            loop_end: String::new(),
            selection: 0..0,
            folder: PathBuf::new(),
            stem: String::new(),
            status: (Level::Info, "Open a WAV or VAG file".into()),
            confirm: None,
            export_errors: Vec::new(),
            output,
            preview: None,
            runs: 0,
            encoded: None,
            job: None,
        }
    }

    /// Open a file.  When it cannot be read, the sound that is open stays.
    pub fn open(&mut self, path: &Path) {
        if self.is_exporting() {
            return self.fail("still exporting; open the file when that is done".into());
        }
        let sound = match Sound::open(path) {
            Ok(sound) => sound,
            Err(e) => return self.fail(e),
        };
        self.preview = None;
        self.encoded = None;
        self.job = None;
        self.confirm = None;
        self.stem = path.file_stem().unwrap_or_default().to_string_lossy().into_owned();
        self.folder = path.parent().map(Path::to_owned).unwrap_or_default();
        let range = match &sound.vag {
            Some(vag) => vag.loop_range,
            None => None,
        };
        self.name = match &sound.vag {
            Some(vag) => vag.name.clone(),
            // A name that does not fit is left to the user, not cut.
            None if check_name(&self.stem).is_ok() => self.stem.clone(),
            None => String::new(),
        };
        self.loop_on = range.is_some();
        let (start, end) = range.unwrap_or((0, last_loop_end(sound.len())));
        (self.loop_start, self.loop_end) = (start.to_string(), end.to_string());
        self.selection = 0..0;
        self.status = (Level::Good, format!("Opened {}", path.display()));
        self.sound = Some(sound);
    }

    fn fail(&mut self, message: String) {
        self.status = (Level::Bad, message);
    }

    /// The loop as typed, `None` when it is off.
    pub fn loop_range(&self) -> Result<Option<(u64, u64)>, LoopError> {
        let Some(sound) = self.sound.as_ref().filter(|_| self.loop_on) else { return Ok(None) };
        check_loop(&self.loop_start, &self.loop_end, sound.len()).map(Some)
    }

    /// Move an end of the loop to the block border next to `to`.  The loop keeps
    /// at least one block.
    pub fn move_loop(&mut self, edge: LoopEdge, to: usize) {
        let (Ok(Some((start, end))), false) = (self.loop_range(), self.is_vag()) else { return };
        let last = last_loop_end(self.sound.as_ref().map_or(0, Sound::len));
        let to = (to as u64 + BLOCK / 2) / BLOCK * BLOCK;
        match edge {
            LoopEdge::Start => self.loop_start = to.min(end - BLOCK).to_string(),
            LoopEdge::End => self.loop_end = to.clamp(start + BLOCK, last).to_string(),
        }
    }

    pub fn select_all(&mut self) {
        self.selection = 0..self.sound.as_ref().map_or(0, Sound::len);
    }

    /// Start with the selection or at the cursor, or stop what plays.
    pub fn play_or_stop(&mut self) {
        if self.is_exporting() {
            return;
        }
        if self.preview.is_some() || self.is_busy() {
            self.stop();
        } else {
            self.play(Mode::Selection);
        }
    }

    pub fn is_vag(&self) -> bool {
        self.sound.as_ref().is_some_and(|s| s.vag.is_some())
    }

    /// The files that an export writes: VAG files from a WAV, a WAV from a VAG.
    pub fn outputs(&self) -> Result<Vec<PathBuf>, String> {
        let sound = self.sound.as_ref().ok_or("no sound is open")?;
        let extension = if sound.vag.is_some() { "wav" } else { "vag" };
        let paths = output_paths(&self.folder, &self.stem, extension, sound.channels.len())?;
        if let Some(p) = paths.iter().find(|p| same_file::is_same_file(p, &sound.path).unwrap_or(false)) {
            return Err(format!("{} is the opened file itself", p.display()));
        }
        Ok(paths)
    }

    fn key(&self) -> Result<Key, String> {
        check_name(&self.name)?;
        let range = self.loop_range().map_err(|e| format!("loop: {}", e.message))?;
        Ok((self.name.clone(), range))
    }

    pub fn play(&mut self, mode: Mode) {
        if self.is_exporting() {
            return;
        }
        // A new request takes the place of one that still waits for the encoder.
        self.preview = None;
        self.job = None;
        let Some(sound) = &self.sound else { return };
        if mode == Mode::Source && sound.vag.is_none() {
            let source = Source::pcm(sound.channels.clone());
            return self.start(mode, source, None);
        }
        if mode == Mode::Selection {
            let part = if self.selection.is_empty() { self.selection.start..sound.len() } else { self.selection.clone() };
            if part.is_empty() {
                return self.fail("the cursor is at the end of the sound".into());
            }
            let source = Source::pcm_part(sound.channels.clone(), part);
            return self.start(mode, source, None);
        }
        if let Some(vag) = &sound.vag {
            let (files, range) = (vec![vag.bytes.clone()], vag.loop_range);
            return self.play_encoded(mode, &files, range);
        }
        match self.key() {
            Ok(key) => self.encode_then(key, Then::Play(mode)),
            Err(e) => self.fail(e),
        }
    }

    fn play_encoded(&mut self, mode: Mode, files: &[Vec<u8>], range: Option<(u64, u64)>) {
        let rate = self.sound.as_ref().map_or(1, |s| s.rate) as usize;
        let from = match (mode, range) {
            (Mode::Loop, Some((_, end))) => (end as usize).saturating_sub(rate),
            (Mode::Loop, None) => return self.fail("the sound has no loop".into()),
            _ => 0,
        };
        match Source::vag(files, from) {
            Ok(source) => self.start(mode, source, range),
            Err(e) => self.fail(e),
        }
    }

    fn start(&mut self, mode: Mode, source: Source, range: Option<(u64, u64)>) {
        let rate = self.sound.as_ref().map_or(1, |s| s.rate);
        match self.output.start(source, rate) {
            Ok(playing) => {
                let what = match (mode, range) {
                    (Mode::Source, _) => "the source".into(),
                    (Mode::Selection, _) if self.selection.is_empty() => format!("from sample {}", self.selection.start),
                    (Mode::Selection, _) => format!("samples {} to {}", self.selection.start, self.selection.end),
                    (_, Some((start, end))) => format!("the encoded sound, loop {start} to {end}"),
                    (_, None) => "the encoded sound".to_string(),
                };
                let note = format!("Playing {what}");
                self.runs += 1;
                self.preview = Some(Preview { mode, playing, note: note.clone(), ended: None });
                self.status = (Level::Info, note);
            }
            Err(e) => self.fail(format!("cannot play: {e}. Editing and export work without it.")),
        }
    }

    pub fn stop(&mut self) {
        self.preview = None;
        if let Some(Job { then: Then::Play(_), .. }) = self.job {
            self.job = None;
        }
        self.status = (Level::Info, "Stopped".into());
    }

    /// What is playing, and the sample it is at.
    pub fn playing(&self) -> Option<(Mode, usize)> {
        self.preview.as_ref().map(|p| (p.mode, p.playing.progress.position()))
    }

    /// The same for the waveform.
    pub fn play_mark(&self) -> Option<Play> {
        let progress = &self.preview.as_ref()?.playing.progress;
        Some(Play { run: self.runs, start: progress.start(), at: progress.position() })
    }

    pub fn is_busy(&self) -> bool {
        self.job.is_some()
    }

    pub fn is_exporting(&self) -> bool {
        matches!(self.job, Some(Job { then: Then::Export { .. }, .. }))
    }

    /// Whether all settings are valid and nothing is being exported.
    pub fn can_export(&self) -> bool {
        !self.is_exporting() && self.outputs().is_ok() && (self.is_vag() || self.key().is_ok())
    }

    /// Export, or ask first when a file is in the way.
    pub fn export(&mut self) {
        if self.is_exporting() {
            return;
        }
        let paths = match self.outputs() {
            Ok(paths) => paths,
            Err(e) => return self.fail(e),
        };
        match existing(&paths) {
            Ok(old) if old.is_empty() => self.export_to(paths, old),
            Ok(old) => self.confirm = Some(old),
            Err(e) => self.fail_export(e),
        }
    }

    /// The answer to [`Model::confirm`].  Only the files that were named are
    /// replaced.
    pub fn answer(&mut self, replace: bool) {
        let Some(old) = self.confirm.take() else { return };
        if !replace {
            self.status = (Level::Info, "Nothing was written".into());
            return;
        }
        match self.outputs() {
            Ok(paths) => self.export_to(paths, old),
            Err(e) => self.fail_export(e),
        }
    }

    fn export_to(&mut self, paths: Vec<PathBuf>, replace: Vec<Existing>) {
        let Some(sound) = &self.sound else { return };
        if sound.vag.is_some() {
            let wav = vagconv::write_wav(&sound.channels[0], 1, sound.rate).map_err(|e| e.to_string());
            return match wav {
                Ok(wav) => self.write(paths, vec![wav], replace),
                Err(e) => self.fail_export(e),
            };
        }
        match self.key() {
            Ok(key) => self.encode_then(key, Then::Export { paths, replace }),
            Err(e) => self.fail(e),
        }
    }

    fn write(&mut self, paths: Vec<PathBuf>, contents: Vec<Vec<u8>>, replace: Vec<Existing>) {
        let names = paths.iter().map(|p| p.display().to_string()).collect::<Vec<_>>().join(" and ");
        let files: Vec<_> = paths.into_iter().zip(contents).collect();
        match write_files(&files, &replace) {
            Ok(()) => self.status = (Level::Good, format!("Wrote {names}")),
            Err(e) => self.fail_export(e),
        }
    }

    fn fail_export(&mut self, message: String) {
        if self.export_errors.last() != Some(&message) {
            self.export_errors.push(message.clone());
        }
        self.fail(format!("The export failed: {message}"));
    }

    /// Encode in the background, unless the sound is there already.
    fn encode_then(&mut self, key: Key, then: Then) {
        if let Some((_, encoded)) = self.encoded.as_ref().filter(|(k, _)| *k == key) {
            let encoded = encoded.clone();
            self.job = None;
            return self.finish(&key, &encoded, then);
        }
        let Some(sound) = &self.sound else { return };
        let (channels, rate, (name, range)) = (sound.channels.clone(), sound.rate, key.clone());
        let (send, result) = mpsc::channel();
        std::thread::spawn(move || {
            // Nobody listens any more when another file was opened.
            let _ = send.send(encode(&channels, rate, &name, range).map(Arc::new));
        });
        self.status = (Level::Info, "Encoding...".into());
        self.job = Some(Job { key, then, result });
    }

    fn finish(&mut self, key: &Key, encoded: &Encoded, then: Then) {
        match then {
            Then::Play(mode) => self.play_encoded(mode, encoded, key.1),
            Then::Export { paths, replace } => self.write(paths, encoded.to_vec(), replace),
        }
    }

    /// Take what the encoder and the sound device have done.  Call it for every
    /// frame of the window.
    pub fn poll(&mut self) {
        if let Some(job) = &self.job {
            let result = match job.result.try_recv() {
                Err(TryRecvError::Empty) => None,
                Ok(result) => Some(result),
                Err(TryRecvError::Disconnected) => Some(Err("the encoder stopped".into())),
            };
            if let Some((result, job)) = result.and_then(|r| Some((r, self.job.take()?))) {
                match result {
                    Ok(encoded) => {
                        self.encoded = Some((job.key.clone(), encoded.clone()));
                        self.finish(&job.key, &encoded, job.then);
                    }
                    Err(e) if matches!(job.then, Then::Export { .. }) => self.fail_export(e),
                    Err(e) => self.fail(e),
                }
            }
        }
        let Some(preview) = &mut self.preview else { return };
        if preview.playing.progress.has_failed() {
            self.preview = None;
            self.fail("the sound device stopped".into());
        } else if preview.playing.progress.is_finished() && preview.ended.get_or_insert_with(Instant::now).elapsed() > TAIL {
            // What an export has said in the meantime stays.
            if self.status.1 == preview.note {
                self.status = (Level::Info, "Played to the end".into());
            }
            self.preview = None;
        }
    }
}
