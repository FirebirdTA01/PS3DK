//! Everything the window can do, without the window.

mod project;
use project::Project;

use std::borrow::Cow;
use std::cell::RefCell;
use std::ops::Range;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver, TryRecvError};
use std::sync::Arc;
use std::time::{Duration, Instant};

use ps3dk_ui::wave::{snap, LoopEdge, Play};
use sound_edit::{Clip, EditError, Editor, Effect, LoopChange, Piece, Rated, State, MAX_LEN};

use crate::audio::{Output, Playing, Source};
use crate::export::{check_wav, existing, output_paths, write_files, Existing};
use crate::sound::{check_loop, check_name, encode, last_loop_end, LoopError, Sound, Vag};

const BLOCK: u64 = SIZE as u64;
/// Below the loudest value, because an encoded sound can go a little above its source.
const PEAK: f64 = -1.0;
const SIZE: usize = vagconv::VAG_SAMPLES_PER_BLOCK;
/// The device still plays its last buffers when the source has ended.
const TAIL: Duration = Duration::from_millis(400);

fn ten_ms(rate: u32) -> usize {
    (rate as usize / 100).max(1)
}

fn samples((start, end): (u64, u64)) -> Range<usize> {
    start as usize..end as usize
}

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
type Samples = Arc<Vec<Vec<i16>>>;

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

/// What the last export has put into its files.
struct Exported {
    samples: Samples,
    rate: u32,
    loop_range: Option<Range<usize>>,
    /// The place in the opened sound that came next behind what was written, also
    /// when new samples stood in between.
    next: Option<usize>,
}

impl Exported {
    /// A VAG ends with its loop; what is behind the loop end is not written.
    fn written(&self) -> usize {
        self.loop_range.as_ref().map_or(self.samples[0].len(), |range| range.end)
    }

    /// Whether `samples` begin with all that was written.  Without a loop that was
    /// everything, so longer ones are an edit.
    fn begins(&self, samples: &Samples, rate: u32) -> bool {
        let end = self.written();
        let fits = |len: usize| len == end || (len > end && self.loop_range.is_some());
        Arc::ptr_eq(&self.samples, samples)
            || (self.rate == rate && self.samples.len() == samples.len() && self.samples.iter().zip(samples.iter()).all(|(a, b)| fits(b.len()) && a[..end] == b[..end]))
    }
}

/// Where the first sample at `place` or behind it that is left of the opened
/// sound was there.
fn first_opened(pieces: &[Piece], place: usize) -> Option<usize> {
    pieces.iter().find(|p| p.at + p.len > place).map(|p| p.from + place.saturating_sub(p.at))
}

/// Whether all of the `len` samples from `place` on are one piece of the opened
/// sound that reaches to its end.
fn is_opened_end(pieces: &[Piece], place: usize, len: usize, opened: usize) -> bool {
    pieces.last().is_some_and(|p| p.at <= place && p.at + p.len == len && p.from + p.len == opened)
}

/// How samples compare with the last export.  Long sounds are compared only once.
#[derive(Clone)]
struct Compared {
    samples: Samples,
    /// The last WAV holds all of them.
    in_wav: bool,
    /// The export begins with them.
    begins: bool,
    /// Behind that they are not the untouched end of the opened file.
    rest: bool,
}

/// The kind of file that an export writes.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Format {
    /// One channel in a file, with the loop, and only up to its end.
    Vag,
    /// All samples as they are, without a loop.
    Wav,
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
    project: Option<Project>,
    pub name: String,
    pub loop_on: bool,
    pub loop_start: String,
    pub loop_end: String,
    /// The selected samples.  An empty range is the cursor.
    pub selection: Range<usize>,
    pub folder: PathBuf,
    stem: String,
    /// `stem` is the user's, not the proposal.
    stem_typed: bool,
    /// What the user has chosen for this file.
    format: Option<Format>,
    pub status: (Level, String),
    /// The existing files that an export would replace; the window asks.
    pub confirm: Option<Vec<Existing>>,
    /// Exports that failed.  They stay until the user dismisses them, because
    /// they can name the only copy of an old file.
    pub export_errors: Vec<String>,
    /// The samples that a click on "Insert silence" puts in.
    pub silence: usize,
    /// The values in the card of the effects, in dB.
    pub volume: f64,
    pub peak: f64,
    /// An effect may cut off what gets too loud.
    pub allow_clipping: bool,
    /// The samples of a crossfade at the loop join, when the user has set them.
    crossfade: Option<usize>,
    /// The rate that a click on "Change sample rate" gives the sound.
    pub new_rate: u32,
    /// How many files were opened.
    pub opened: u64,
    whole_blocks: bool,
    editor: Option<Editor>,
    /// The samples as they were opened, and the VAG file that holds them.
    original: Option<(Samples, Option<Vag>)>,
    opened_rate: u32,
    /// The last export as VAG.
    exported: Option<Exported>,
    /// The samples and the rate of the last export as WAV.
    wav: Option<(Samples, u32)>,
    compared: RefCell<Option<Compared>>,
    clip: Option<Clip>,
    output: Box<dyn Output>,
    preview: Option<Preview>,
    /// How many previews were started.
    runs: u64,
    encoded: Option<(Key, Encoded)>,
    job: Option<Job>,
    /// The change of the sample rate that runs, and whether it may clip.
    rating: Option<(Receiver<Rated>, bool)>,
}

impl Model {
    pub fn new(output: Box<dyn Output>) -> Model {
        Model {
            sound: None,
            project: None,
            name: String::new(),
            loop_on: false,
            loop_start: String::new(),
            loop_end: String::new(),
            selection: 0..0,
            folder: PathBuf::new(),
            stem: String::new(),
            stem_typed: false,
            format: None,
            status: (Level::Info, "Open a WAV, AIFF, VAG or .vagproj file".into()),
            confirm: None,
            export_errors: Vec::new(),
            silence: 1000,
            volume: 0.0,
            peak: PEAK,
            allow_clipping: false,
            crossfade: None,
            new_rate: 1,
            opened: 0,
            whole_blocks: true,
            editor: None,
            original: None,
            opened_rate: 0,
            exported: None,
            wav: None,
            compared: RefCell::new(None),
            clip: None,
            output,
            preview: None,
            runs: 0,
            encoded: None,
            job: None,
            rating: None,
        }
    }

    /// Open a file.  When it cannot be read, the sound that is open stays.
    pub fn open(&mut self, path: &Path) {
        if let Some(what) = self.working() {
            return self.fail(format!("still {what}; open the file when that is done"));
        }
        // Stage the whole replacement before dropping playback, history or settings.
        let (sound, project, note) = if path.extension().is_some_and(|ext| ext.eq_ignore_ascii_case("vagproj")) {
            match Project::open(path) {
                Ok((sound, p, note)) => (sound, Some(p), note),
                Err(e) => return self.fail(format!("{}: {e}", path.display())),
            }
        } else {
            match Sound::open(path) {
                Ok(sound) => (sound, None, String::new()),
                Err(e) => return self.fail(e),
            }
        };
        self.preview = None;
        self.encoded = None;
        self.job = None;
        self.confirm = None;
        self.project = project;
        self.format = None;
        self.stem_typed = self.project.is_some();
        let range = if let Some(p) = &self.project {
            self.stem = p.stem.clone();
            self.folder = p.folder.clone();
            self.name = p.settings.name.clone().unwrap_or_default();
            p.range
        } else {
            self.stem = path.file_stem().unwrap_or_default().to_string_lossy().into_owned();
            self.folder = path.parent().map(Path::to_owned).unwrap_or_default();
            self.name = match &sound.vag {
                Some(vag) => vag.name.clone(),
                // A name that does not fit is left to the user, not cut.
                None if check_name(&self.stem).is_ok() => self.stem.clone(),
                None => String::new(),
            };
            sound.vag.as_ref().and_then(|v| v.loop_range)
        };
        self.loop_on = range.is_some();
        let (start, end) = range.unwrap_or((0, last_loop_end(sound.len())));
        (self.loop_start, self.loop_end) = (start.to_string(), end.to_string());
        self.selection = 0..0;
        self.opened += 1;
        self.original = Some((sound.channels.clone(), sound.vag.clone()));
        self.exported = None;
        self.wav = None;
        self.compared = RefCell::new(None);
        self.whole_blocks = true;
        (self.volume, self.peak, self.allow_clipping) = (0.0, PEAK, false);
        (self.crossfade, self.new_rate, self.opened_rate) = (None, sound.rate, sound.rate);
        self.editor = Some(Editor::new(State::new(sound.channels.clone(), sound.rate, range.map(samples))));
        self.status = (Level::Good, format!("Opened {}", path.display()));
        if !note.is_empty() {
            self.status.1.push_str(&format!(". {note}"));
        }
        self.sound = Some(sound);
        self.propose_name();
    }

    pub fn set_folder(&mut self, folder: PathBuf) {
        self.folder = folder;
        self.propose_name();
    }

    /// The kind of file that is written: a WAV from an opened VAG, else a VAG,
    /// until the user chooses.
    pub fn format(&self) -> Format {
        self.format.unwrap_or(if self.is_vag() { Format::Wav } else { Format::Vag })
    }

    pub fn set_format(&mut self, format: Format) {
        self.format = Some(format);
        self.propose_name();
    }

    /// The file name of the export without its extension.
    pub fn stem(&self) -> &str {
        &self.stem
    }

    /// The user has edited the file name.  Only here is decided whose name it is:
    /// the one that is proposed now stays automatic, every other one is the user's
    /// and never changes by itself.
    pub fn set_stem(&mut self, stem: String) {
        self.stem = stem;
        self.stem_typed = self.stem != self.proposal();
    }

    /// The name of the opened file, or another one when the export would write over
    /// that file.
    fn proposal(&self) -> String {
        let Some(sound) = &self.sound else { return String::new() };
        let name = sound.path.file_stem().unwrap_or_default().to_string_lossy().into_owned();
        let taken = self.paths(&name).is_ok_and(|paths| self.opened_file(&paths).is_some());
        if taken { name + "_edited" } else { name }
    }

    /// The file name, and whether it is the user's.
    pub fn stem_state(&self) -> (String, bool) {
        (self.stem.clone(), self.stem_typed)
    }

    /// Go back to an earlier [`Model::stem_state`], when the user gives up typing.
    pub fn restore_stem(&mut self, (stem, typed): (String, bool)) {
        (self.stem, self.stem_typed) = (stem, typed);
        self.propose_name();
    }

    fn propose_name(&mut self) {
        if !self.stem_typed {
            self.stem = self.proposal();
        }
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
        // The loop that was shown before the click is the one that comes out.
        if self.is_converting() {
            return;
        }
        let Ok(Some((start, end))) = self.loop_range() else { return };
        let last = last_loop_end(self.sound.as_ref().map_or(0, Sound::len));
        let to = (to as u64 + BLOCK / 2) / BLOCK * BLOCK;
        match edge {
            LoopEdge::Start => self.loop_start = to.min(end - BLOCK).to_string(),
            LoopEdge::End => self.loop_end = to.clamp(start + BLOCK, last).to_string(),
        }
    }

    /// The loop for an edit.  It need not be on whole blocks: an edit before it
    /// can have moved it, and the user corrects that before the export.
    fn typed_loop(&self) -> Result<Option<Range<usize>>, String> {
        if !self.loop_on {
            return Ok(None);
        }
        let len = self.sound.as_ref().map_or(0, Sound::len);
        let read = |text: &str| text.trim().parse::<usize>().ok();
        match (read(&self.loop_start), read(&self.loop_end)) {
            (Some(start), Some(end)) if start < end && end <= len => Ok(Some(start..end)),
            _ => Err("correct the loop first, or switch it off".into()),
        }
    }

    /// Make a change to the samples.  `act` gives what the status says.
    fn edit(&mut self, act: impl FnOnce(&mut Editor) -> Result<(String, LoopChange), EditError>) {
        self.edit_or_not(|editor| act(editor).map(Some));
    }

    /// `None` means that the sound is as before, and there is no step to undo.
    fn edit_or_not(&mut self, act: impl FnOnce(&mut Editor) -> Result<Option<(String, LoopChange)>, EditError>) {
        if let Some(what) = self.working() {
            return self.fail(format!("still {what}; change the sound when that is done"));
        }
        let range = match self.typed_loop() {
            Ok(range) => range,
            Err(e) => return self.fail(e),
        };
        let Some(editor) = &mut self.editor else { return };
        editor.set_loop(range);
        self.act(act);
    }

    /// [`Self::edit_or_not`] with the loop that the editor has.
    fn act(&mut self, act: impl FnOnce(&mut Editor) -> Result<Option<(String, LoopChange)>, EditError>) {
        let Some(editor) = &mut self.editor else { return };
        editor.select(self.selection.clone());
        match act(editor) {
            Ok(None) => self.status = (Level::Info, "Nothing changed".into()),
            Ok(Some((done, change))) => {
                self.take_state();
                let end = match change {
                    LoopChange::Kept => "",
                    LoopChange::Changed => ". The loop has changed with it",
                    LoopChange::Removed => ". Nothing of the loop is left, so it is off",
                };
                self.status = (Level::Good, format!("{done}{end}"));
            }
            Err(e) => self.fail(e.to_string()),
        }
    }

    /// Show the state of the editor.
    fn take_state(&mut self) {
        let (Some(editor), Some(sound)) = (&self.editor, &mut self.sound) else { return };
        let state = editor.state().clone();
        // The samples of the opened file are those of its VAG blocks; all others
        // must be encoded.
        sound.vag = self.original.as_ref().filter(|(old, _)| Arc::ptr_eq(old, &state.channels)).and_then(|(_, vag)| vag.clone());
        sound.channels = state.channels;
        if std::mem::replace(&mut sound.rate, state.rate) != state.rate {
            self.new_rate = state.rate;
        }
        self.selection = state.selection;
        self.loop_on = state.loop_range.is_some();
        let range = state.loop_range.unwrap_or(0..last_loop_end(sound.len()) as usize);
        (self.loop_start, self.loop_end) = (range.start.to_string(), range.end.to_string());
        // They belong to the old samples.
        self.preview = None;
        self.job = None;
        self.encoded = None;
        self.propose_name();
    }

    /// Whether the samples differ from the opened file.
    pub fn is_edited(&self) -> bool {
        match (&self.sound, &self.original) {
            (Some(sound), Some((old, _))) => !Arc::ptr_eq(&sound.channels, old),
            _ => false,
        }
    }

    /// Whether the opened file is a VAG, also when its samples were edited since.
    pub fn from_vag(&self) -> bool {
        self.original.as_ref().is_some_and(|(_, vag)| vag.is_some())
    }

    /// Whether an edit has moved samples of an opened VAG off its blocks, so that
    /// they are compressed a second time.
    pub fn is_shifted(&self) -> bool {
        self.from_vag() && self.editor.as_ref().is_some_and(|editor| editor.state().shifted(SIZE))
    }

    /// Whether an effect has changed samples of an opened VAG.
    pub fn is_treated(&self) -> bool {
        self.from_vag() && self.editor.as_ref().is_some_and(|editor| !editor.state().treated.is_empty())
    }

    /// The switch for an opened VAG.
    pub fn whole_blocks(&self) -> bool {
        self.whole_blocks
    }

    pub fn set_whole_blocks(&mut self, on: bool) {
        self.whole_blocks = on;
        let (step, len) = (self.step(), self.sound.as_ref().map_or(0, Sound::len));
        self.selection = snap(self.selection.start, step, len)..snap(self.selection.end, step, len);
    }

    /// Selections are whole multiples of this.  The loop has its own rule.
    pub fn step(&self) -> usize {
        if self.whole_blocks && self.from_vag() { SIZE } else { 1 }
    }

    /// The samples that "Insert silence" puts in: `silence`, in whole steps.
    pub fn silence_len(&self) -> usize {
        let step = self.step();
        snap(self.silence, step, MAX_LEN / step * step).max(step)
    }

    /// What would be lost with this sound: samples or a loop that are neither in
    /// the opened file nor in those of the last export.  A loop that has only moved
    /// with an edit is not named.
    pub fn unsaved(&self) -> Option<&'static str> {
        if self.project_changed() {
            return Some(if self.is_edited() { "the edits and project settings" } else { "the project settings" });
        }
        if self.project.is_some() && !self.is_edited() {
            return None;
        }
        let (sound, editor, (original, vag)) = (self.sound.as_ref()?, self.editor.as_ref()?, self.original.as_ref()?);
        // What is typed and is no loop counts as a change.
        let range = self.typed_loop().ok();
        let opened = vag.as_ref().and_then(|vag| vag.loop_range).map(samples);
        if Arc::ptr_eq(&sound.channels, original) && range.as_ref() == Some(&opened) {
            return None;
        }
        let Compared { in_wav, begins, rest, .. } = self.compare(sound, original, &editor.state().pieces);
        let exported = self.exported.as_ref().filter(|_| begins);
        // No work of the user: the loop of the opened file or of the last VAG, as it is
        // in that file or as the edits have moved it.
        let state = editor.state();
        let last = self.exported.as_ref().map(|e| &e.loop_range);
        // The numbers in a file are places only at the rate of that file.  The moved ones
        // are right at every rate, and so is no loop in the last VAG: a step from before
        // that export does not know of it.
        let known = [
            Some(&opened).filter(|_| self.opened_rate == sound.rate),
            Some(&state.opened_loop),
            self.exported.as_ref().filter(|e| e.loop_range.is_none() || e.rate == sound.rate).map(|e| &e.loop_range),
            last.and(Some(&state.saved_loop)),
        ];
        let looped = range.is_none() || !known.contains(&range.as_ref());
        let rest = rest && !in_wav;
        let edits = !Arc::ptr_eq(&sound.channels, original) && exported.is_none() && !in_wav;
        match (edits, rest, looped) {
            (true, _, true) => Some("the edits and the loop"),
            (true, _, false) => Some("the edits"),
            (false, true, true) => Some("the loop, and the sound behind the exported loop end"),
            (false, true, false) => Some("the sound behind the loop end, which was not exported"),
            (false, false, true) => Some("the loop"),
            (false, false, false) => None,
        }
    }

    fn compare(&self, sound: &Sound, original: &Samples, pieces: &[Piece]) -> Compared {
        let mut last = self.compared.borrow_mut();
        if let Some(known) = last.as_ref().filter(|known| Arc::ptr_eq(&known.samples, &sound.channels)) {
            return known.clone();
        }
        let exported = self.exported.as_ref().filter(|e| e.begins(&sound.channels, sound.rate));
        // The samples of the opened file are safe whatever was exported.
        let rest = exported.filter(|_| !Arc::ptr_eq(&sound.channels, original)).is_some_and(|e| {
            let (end, len) = (e.written(), sound.len());
            len > end && !(is_opened_end(pieces, end, len, original[0].len()) && first_opened(pieces, end) == e.next)
        });
        let in_wav = self.wav.as_ref().is_some_and(|(samples, rate)| *rate == sound.rate && *samples == sound.channels);
        last.insert(Compared { samples: sound.channels.clone(), in_wav, begins: exported.is_some(), rest }).clone()
    }

    pub fn has_clip(&self) -> bool {
        self.clip.is_some()
    }

    /// Gives whether something was copied.
    pub fn copy(&mut self) -> bool {
        let Some(editor) = &mut self.editor else { return false };
        editor.select(self.selection.clone());
        match editor.copy() {
            Ok(clip) => {
                self.status = (Level::Good, format!("Copied {} samples", clip.channels[0].len()));
                self.clip = Some(clip);
                true
            }
            Err(e) => {
                self.fail(e.to_string());
                false
            }
        }
    }

    /// Gives whether something was cut.
    pub fn cut(&mut self) -> bool {
        let mut cut = None;
        self.edit(|editor| {
            let (clip, change) = editor.cut()?;
            let done = format!("Cut {} samples", clip.channels[0].len());
            cut = Some(clip);
            Ok((done, change))
        });
        let done = cut.is_some();
        if done {
            self.clip = cut;
        }
        done
    }

    pub fn paste(&mut self) {
        let Some(clip) = self.clip.take() else { return self.fail("nothing was copied yet".into()) };
        self.edit(|editor| {
            let change = editor.paste(&clip)?;
            Ok((format!("Pasted {} samples", clip.channels[0].len()), change))
        });
        self.clip = Some(clip);
    }

    pub fn delete(&mut self) {
        let count = self.selection.len();
        self.edit(|editor| Ok((format!("Deleted {count} samples"), editor.delete()?)));
    }

    /// Keep only the selection.
    pub fn trim(&mut self) {
        let count = self.selection.len();
        if count > 0 && self.sound.as_ref().is_some_and(|sound| self.selection == (0..sound.len())) {
            // No edit: a VAG stays the file it is, and what plays goes on.
            self.status = (Level::Info, "The whole sound is selected, nothing to trim".into());
            return;
        }
        self.edit(|editor| Ok((format!("Kept {count} samples"), editor.trim()?)));
    }

    pub fn insert_silence(&mut self) {
        let count = self.silence_len();
        self.edit(|editor| Ok((format!("Inserted {count} samples of silence"), editor.insert_silence(count)?)));
    }

    /// Change the selected samples, or all when nothing is selected.
    pub fn apply_effect(&mut self, effect: Effect) {
        let (count, may_clip) = (self.effect_range().len(), self.allow_clipping);
        self.edit_or_not(|editor| {
            let Some(done) = editor.apply_effect(effect, may_clip)? else { return Ok(None) };
            let value = match effect {
                Effect::Volume(db) => format!(" {db:+.1} dB"),
                Effect::Normalize(db) => format!(" to {db:.1} dB"),
                _ => String::new(),
            };
            let cut = if done.clipped > 0 { format!(". {} were too loud and are cut off", done.clipped) } else { String::new() };
            Ok(Some((format!("{effect}{value} on {count} samples{cut}"), done.change)))
        });
    }

    /// Both channels become their middle, always in the whole sound.
    pub fn to_mono(&mut self) {
        self.edit_or_not(|editor| Ok(editor.to_mono().map(|change| ("Stereo to mono".into(), change))));
    }

    /// Give the whole sound the rate `new_rate`.
    pub fn change_rate(&mut self) {
        if let Some(what) = self.working() {
            return self.fail(format!("still {what}; change the sound when that is done"));
        }
        // It would write the sound as it was before.
        if self.confirm.is_some() {
            return self.fail("first answer the question about the old files".into());
        }
        let range = match self.typed_loop() {
            Ok(range) => range,
            Err(e) => return self.fail(e),
        };
        let Some(editor) = &mut self.editor else { return };
        editor.set_loop(range);
        match editor.start_rate(self.new_rate) {
            Ok(None) => self.status = (Level::Info, "Nothing changed".into()),
            Ok(Some(rating)) => {
                let (send, result) = mpsc::channel();
                std::thread::spawn(move || drop(send.send(rating.run())));
                // Nothing can be stopped by hand until it is done.
                self.preview = None;
                self.job = None;
                self.rating = Some((result, self.allow_clipping));
                self.status = (Level::Info, format!("Changing the sample rate to {} Hz...", self.new_rate));
            }
            Err(e) => self.fail(e.to_string()),
        }
    }

    fn finish_rate(&mut self, rated: Rated, may_clip: bool) {
        self.act(|editor| {
            let (old, old_len, old_rate) = (editor.state().loop_range.clone(), editor.state().len(), editor.state().rate);
            let Some(done) = editor.put_rated(rated, SIZE, may_clip)? else { return Ok(None) };
            let (rate, len) = (editor.state().rate, editor.state().len());
            let moved = old.map_or(String::new(), |old| {
                let new = sound_edit::rated_loop(&old, old_len, old_rate, rate, SIZE);
                let click = if new.exact { "" } else { ", the nearest blocks, so its join can click" };
                new.range.map_or(format!(". Both ends of the loop {} to {} would be the same block", old.start, old.end), |r| format!(". The loop {} to {} became {} to {}{click}", old.start, old.end, r.start, r.end))
            });
            let cut = if done.clipped > 0 { format!(". {} samples were too loud and are cut off", done.clipped) } else { String::new() };
            Ok(Some((format!("Sample rate {rate} Hz, {len} samples{cut}{moved}"), done.change)))
        });
    }

    /// Why the sound cannot have the rate `new_rate`.
    pub fn rate_blocked(&self) -> Option<String> {
        self.editor.as_ref()?.start_rate(self.new_rate).err().map(|e| e.to_string())
    }

    /// The loop, and what `new_rate` would do to it.
    pub fn rated_loop(&self) -> Option<(Range<usize>, sound_edit::RatedLoop)> {
        let (sound, range) = (self.sound.as_ref()?, self.typed_loop().ok()??);
        let new = sound_edit::rated_loop(&range, sound.len(), sound.rate, self.new_rate, SIZE);
        Some((range, new))
    }

    /// The most samples that a crossfade at the join can have.  `None` without a
    /// valid loop.
    pub fn longest_crossfade(&self) -> Option<usize> {
        Some(sound_edit::longest_crossfade(&samples(self.loop_range().ok()??)))
    }

    /// The samples of a crossfade: what the user has set, else 10 ms at the rate of the
    /// sound.
    pub fn crossfade(&self) -> usize {
        self.crossfade.unwrap_or(self.proposed_crossfade())
    }

    /// The user has set another number.  The proposed one makes it a proposal again.
    pub fn set_crossfade(&mut self, count: usize) {
        self.crossfade = Some(count).filter(|&count| count != self.proposed_crossfade());
    }

    fn proposed_crossfade(&self) -> usize {
        self.sound.as_ref().map_or(1, |sound| ten_ms(sound.rate))
    }

    pub fn crossfade_loop(&mut self) {
        let count = self.crossfade();
        self.edit_or_not(|editor| Ok(editor.crossfade_loop(count)?.map(|change| (format!("Crossfade of {count} samples at the join"), change))));
    }

    /// The samples that an effect changes.
    pub fn effect_range(&self) -> Range<usize> {
        let len = self.sound.as_ref().map_or(0, Sound::len);
        if self.selection.is_empty() { 0..len } else { self.selection.start.min(len)..self.selection.end.min(len) }
    }

    /// The step that [`Model::undo`] takes back.
    pub fn undo_name(&self) -> Option<&'static str> {
        self.editor.as_ref()?.undo_name()
    }

    pub fn redo_name(&self) -> Option<&'static str> {
        self.editor.as_ref()?.redo_name()
    }

    pub fn undo(&mut self) {
        self.go("Undone", Editor::undo);
    }

    pub fn redo(&mut self) {
        self.go("Done again", Editor::redo);
    }

    fn go(&mut self, what: &str, step: fn(&mut Editor) -> Option<&'static str>) {
        if let Some(what) = self.working() {
            return self.fail(format!("still {what}; change the sound when that is done"));
        }
        let range = self.typed_loop();
        let Some(editor) = &mut self.editor else { return };
        // The way back must lead to what the user sees now.
        editor.select(self.selection.clone());
        if let Ok(range) = range {
            editor.set_loop(range);
        }
        if let Some(name) = step(editor) {
            self.take_state();
            self.status = (Level::Info, format!("{what}: {name}"));
        }
    }

    pub fn select_all(&mut self) {
        self.selection = 0..self.sound.as_ref().map_or(0, Sound::len);
    }

    /// Start with the selection or at the cursor, or stop what plays.
    pub fn play_or_stop(&mut self) {
        if self.is_working() {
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

    /// An edit drops the opened blocks until undo restores the original samples.
    /// The name can be changed in the header without touching those blocks.
    pub(crate) fn original_vag(&self, range: Option<(u64, u64)>) -> Option<&Vag> {
        let sound = self.sound.as_ref()?;
        sound.vag.as_ref().filter(|v| sound.rate == self.opened_rate && v.loop_range == range)
    }

    /// The files that an export writes.
    pub fn outputs(&self) -> Result<Vec<PathBuf>, String> {
        let paths = self.paths(&self.stem)?;
        if let Some(file) = self.project_path() {
            if paths.iter().any(|p| project::same_target(p, file)) {
                return Err(format!("the output would replace the open project {}", file.display()));
            }
        }
        match self.opened_file(&paths) {
            Some(p) => Err(format!("{} is the opened file itself", p.display())),
            None => Ok(paths),
        }
    }

    fn paths(&self, stem: &str) -> Result<Vec<PathBuf>, String> {
        let sound = self.sound.as_ref().ok_or("no sound is open")?;
        let (extension, files) = match self.format() {
            Format::Vag => ("vag", sound.channels.len()),
            Format::Wav => ("wav", 1),
        };
        output_paths(&self.folder, stem, extension, files)
    }

    /// The path that is the opened file.
    fn opened_file<'a>(&self, paths: &'a [PathBuf]) -> Option<&'a PathBuf> {
        let sound = self.sound.as_ref()?;
        paths.iter().find(|p| same_file::is_same_file(p, &sound.path).unwrap_or(false))
    }

    fn key(&self) -> Result<Key, String> {
        check_name(&self.name)?;
        let range = self.loop_range().map_err(|e| format!("loop: {}", e.message))?;
        Ok((self.name.clone(), range))
    }

    /// The key for listening.  The header name cannot be heard, so a wrong one does
    /// not matter; a valid one lets the export use the same encoded sound.
    fn preview_key(&self) -> Result<Key, String> {
        let name = if check_name(&self.name).is_ok() { self.name.clone() } else { String::new() };
        let range = self.loop_range().map_err(|e| format!("loop: {}", e.message))?;
        Ok((name, range))
    }

    pub fn play(&mut self, mode: Mode) {
        if self.is_working() {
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
        // With another loop it must be encoded: the loop is in the blocks.
        if let Some(vag) = self.loop_range().ok().and_then(|range| self.original_vag(range)) {
            let (files, range) = (vec![vag.bytes.clone()], vag.loop_range);
            return self.play_encoded(mode, &files, range);
        }
        match self.preview_key() {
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
        self.job.is_some() || self.is_converting()
    }

    /// Whether another sample rate is being made.
    pub fn is_converting(&self) -> bool {
        self.rating.is_some()
    }

    /// What must end before the sound can change, be played or be written.
    fn working(&self) -> Option<&'static str> {
        match () {
            _ if self.is_exporting() => Some("exporting"),
            _ if self.is_converting() => Some("changing the sample rate"),
            _ => None,
        }
    }

    pub fn is_working(&self) -> bool {
        self.working().is_some()
    }

    pub fn is_exporting(&self) -> bool {
        matches!(self.job, Some(Job { then: Then::Export { .. }, .. }))
    }

    /// Why nothing can be exported now.
    pub fn export_blocked(&self) -> Option<String> {
        if self.is_exporting() {
            return Some("an export is running".into());
        }
        if self.is_converting() {
            return Some("the sample rate is being changed".into());
        }
        let settings = match (self.format(), &self.sound) {
            // Before its bytes are put together: they can need as much memory again.
            (Format::Wav, Some(sound)) => check_wav(sound.len() as u64, sound.channels.len() as u64, sound.rate),
            _ => self.key().map(drop),
        };
        self.outputs().map(drop).and(settings).err()
    }

    /// Export, or ask first when a file is in the way.
    pub fn export(&mut self) {
        if self.is_exporting() {
            return;
        }
        // Before the question about old files: nothing would be written.
        if let Some(why) = self.export_blocked() {
            return self.fail(format!("Not possible now: {why}"));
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
        if let Some(what) = self.working() {
            return self.fail(format!("still {what}; nothing was written"));
        }
        match self.outputs() {
            Ok(paths) => self.export_to(paths, old),
            Err(e) => self.fail_export(e),
        }
    }

    fn export_to(&mut self, paths: Vec<PathBuf>, replace: Vec<Existing>) {
        let Some(sound) = &self.sound else { return };
        if self.format() == Format::Wav {
            let (channels, rate) = (sound.channels.clone(), sound.rate);
            // Mono is written as it is; a long sound needs no second copy.
            let samples = match &channels[..] {
                [mono] => Cow::Borrowed(&mono[..]),
                sides => Cow::Owned((0..sound.len()).flat_map(|i| sides.iter().map(move |side| side[i])).collect()),
            };
            return match vagconv::write_wav(&samples, channels.len() as u16, rate) {
                Ok(wav) => {
                    if self.write(paths, vec![wav], replace) {
                        self.wav = Some((channels, rate));
                        self.compared = RefCell::new(None);
                    }
                }
                Err(e) => self.fail_export(e.to_string()),
            };
        }
        match self.key() {
            Ok(key) => self.encode_then(key, Then::Export { paths, replace }),
            Err(e) => self.fail(e),
        }
    }

    /// Gives whether the files were written.
    fn write(&mut self, paths: Vec<PathBuf>, contents: Vec<Vec<u8>>, replace: Vec<Existing>) -> bool {
        if let Err(e) = self.prepare_project_export(&paths) {
            self.fail_export(e);
            return false;
        }
        let names = paths.iter().map(|p| p.display().to_string()).collect::<Vec<_>>().join(" and ");
        let files: Vec<_> = paths.into_iter().zip(contents).collect();
        match write_files(&files, &replace) {
            Ok(()) => {
                self.status = (Level::Good, format!("Wrote {names}"));
                true
            }
            Err(e) => {
                self.fail_export(e);
                false
            }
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
        // An opened VAG already has its loop flags. Encoding its decoded
        // samples again could change the join even on an untouched file.
        if let Some(vag) = self.original_vag(key.1) {
            let mut file = vag.bytes.clone();
            if key.0 != vag.name {
                let name = &mut file[0x20..vagconv::VAG_HEADER_SIZE];
                name.fill(0);
                name[..key.0.len()].copy_from_slice(key.0.as_bytes());
            }
            self.job = None;
            return self.finish(&key, &[file], then);
        }
        let (channels, rate, (name, range)) = (sound.channels.clone(), sound.rate, key.clone());
        let (send, result) = mpsc::channel();
        std::thread::spawn(move || {
            // Nobody listens any more when another file was opened.
            let _ = send.send(encode(&channels, rate, &name, range).map(Arc::new));
        });
        self.status = (Level::Info, "Encoding...".into());
        self.job = Some(Job { key, then, result });
    }

    fn finish(&mut self, key: &Key, encoded: &[Vec<u8>], then: Then) {
        match then {
            Then::Play(mode) => self.play_encoded(mode, encoded, key.1),
            Then::Export { paths, replace } => {
                if !self.write(paths, encoded.to_vec(), replace) {
                    return;
                }
                // Not the loop as it is typed now: that can have changed since.
                let range = key.1.map(samples);
                if let (Some(sound), Some(editor)) = (&self.sound, &mut self.editor) {
                    editor.mark_saved(range.clone());
                    let written = range.as_ref().map_or(sound.len(), |range| range.end);
                    let next = first_opened(&editor.state().places, written);
                    self.exported = Some(Exported { samples: sound.channels.clone(), rate: sound.rate, loop_range: range, next });
                    self.compared = RefCell::new(None);
                }
            }
        }
    }

    /// Take what the encoder and the sound device have done.  Call it for every
    /// frame of the window.
    pub fn poll(&mut self) {
        if let Some((result, may_clip)) = &self.rating {
            let (result, may_clip) = (result.try_recv(), *may_clip);
            if !matches!(result, Err(TryRecvError::Empty)) {
                self.rating = None;
                match result {
                    Ok(rated) => self.finish_rate(rated, may_clip),
                    Err(_) => self.fail("the change of the sample rate stopped".into()),
                }
            }
        }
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
