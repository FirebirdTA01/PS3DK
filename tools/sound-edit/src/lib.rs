//! Editing of 16-bit sounds, without a window.
//!
//! [`Editor`] holds a sound, its loop and the selection, and every change can be
//! undone.  Positions are borders between samples: 0 is before the first sample
//! and the length is behind the last one.  An empty selection is the cursor.
//!
//! All channels always have the same length, and a change is made to all of them.

mod effects;
mod rate;

use std::fmt;
use std::ops::Range;
use std::sync::Arc;

pub use effects::{clips, level, longest_crossfade, loudest_volume, Done, Effect, PEAK_DB, VOLUME_DB};
pub use rate::{rated_loop, resample_loop, Rated, RatedLoop, Rating, MAX_RATE_FACTOR};

/// Samples of the opened sound that are still there, one after the other.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Piece {
    /// Where they are now.
    pub at: usize,
    /// Where they were in the opened sound.
    pub from: usize,
    pub len: usize,
}

impl Piece {
    fn within(&self, range: Range<usize>) -> Option<Piece> {
        let (start, end) = (self.at.max(range.start), (self.at + self.len).min(range.end));
        (start < end).then(|| Piece { at: start, from: self.from + (start - self.at), len: end - start })
    }
}

/// One state of the sound.  A copy shares the samples.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct State {
    /// One or two channels of equal length.
    pub channels: Arc<Vec<Vec<i16>>>,
    pub rate: u32,
    pub loop_range: Option<Range<usize>>,
    /// Where the loop of the opened sound is after the edits.  With another
    /// `loop_range` the user has changed the loop.
    pub opened_loop: Option<Range<usize>>,
    /// The same from the last time the sound was saved.
    pub saved_loop: Option<Range<usize>>,
    /// What is left of the opened sound with its old samples, in order.
    pub pieces: Vec<Piece>,
    /// The same, but an effect takes nothing out of it: which place of the opened
    /// sound each sample stands for, whatever its value is now.
    pub places: Vec<Piece>,
    /// Where an effect has changed samples of the opened sound, in order.
    pub treated: Vec<Range<usize>>,
    pub selection: Range<usize>,
}

impl State {
    /// A sound as it was opened.
    pub fn new(channels: Arc<Vec<Vec<i16>>>, rate: u32, loop_range: Option<Range<usize>>) -> State {
        let pieces = vec![Piece { at: 0, from: 0, len: channels[0].len() }];
        State { channels, rate, opened_loop: loop_range.clone(), saved_loop: loop_range.clone(), loop_range, places: pieces.clone(), pieces, treated: Vec::new(), selection: 0..0 }
    }

    /// Whether samples of the opened sound that filled a block of `size` samples
    /// do not fill a block any more.
    pub fn shifted(&self, size: usize) -> bool {
        self.pieces.iter().any(|p| {
            let skip = p.from.next_multiple_of(size) - p.from;
            skip + size <= p.len && (p.at + skip) % size != 0
        })
    }

    /// Samples per channel.
    pub fn len(&self) -> usize {
        self.channels[0].len()
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    fn bytes(&self) -> usize {
        self.channels.iter().map(|c| c.len() * 2).sum()
    }
}

/// Copied samples.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Clip {
    pub channels: Vec<Vec<i16>>,
    pub rate: u32,
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum EditError {
    NothingSelected,
    /// The change would leave no samples.
    NothingLeft,
    /// The clip has another sample rate; it would play at the wrong pitch.
    OtherRate { clip: u32, sound: u32 },
    /// The clip has no channel, or channels of different lengths.
    BadClip,
    TooLong,
    /// One rate is 0, or more than [`MAX_RATE_FACTOR`] times the other.
    RateFactor { from: u32, to: u32 },
    /// A block of 0 samples.
    NoBlock,
    /// An effect would cut off so many samples.
    TooLoud(usize),
    NoLoop,
    CrossfadeLength { count: usize, most: usize },
}

impl fmt::Display for EditError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            EditError::NothingSelected => write!(f, "nothing is selected"),
            EditError::NothingLeft => write!(f, "no samples would be left"),
            EditError::OtherRate { clip, sound } => write!(f, "the copied samples have {clip} Hz and the sound has {sound} Hz"),
            EditError::BadClip => write!(f, "the channels of the copied samples do not fit together"),
            EditError::NoLoop => write!(f, "there is no loop"),
            EditError::CrossfadeLength { count, most } => write!(f, "a crossfade of {count} samples does not fit; this loop can have 1 to {most}"),
            EditError::TooLong => write!(f, "the sound would be too long"),
            EditError::RateFactor { from, to } => write!(f, "{from} Hz and {to} Hz are too far apart; one can be at most {MAX_RATE_FACTOR} times the other"),
            EditError::NoBlock => write!(f, "a block has no samples"),
            EditError::TooLoud(count) => write!(f, "{count} samples would be too loud and cut off; switch on \"Allow clipping\" to do it anyway"),
        }
    }
}

impl std::error::Error for EditError {}

/// What a change did to the loop.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LoopChange {
    /// The same samples repeat, perhaps at another place.
    Kept,
    /// Samples inside the loop were added, removed or replaced.
    Changed,
    /// Nothing of the loop is left.
    Removed,
}

/// The samples per channel that a sound can have.  The size field of a WAV file
/// has 32 bits.
pub const MAX_LEN: usize = 500_000_000;
/// The oldest steps are forgotten when all of them hold more than this.
const UNDO_BYTES: usize = 512 << 20;

pub struct Editor {
    now: State,
    /// The states before each step and the name of the step.
    undo: Vec<(&'static str, State)>,
    redo: Vec<(&'static str, State)>,
    limit: usize,
    max_len: usize,
}

impl Editor {
    /// # Panics
    /// When there is no channel or the channels differ in length.
    pub fn new(state: State) -> Editor {
        assert!(!state.channels.is_empty() && state.channels.iter().all(|c| c.len() == state.len()));
        Editor { now: state, undo: Vec::new(), redo: Vec::new(), limit: UNDO_BYTES, max_len: MAX_LEN }
    }

    /// Keep fewer or more bytes of old states.
    pub fn with_undo_limit(mut self, bytes: usize) -> Editor {
        self.limit = bytes;
        self
    }

    /// Allow fewer samples per channel than [`MAX_LEN`].
    pub fn with_max_len(mut self, samples: usize) -> Editor {
        self.max_len = samples.min(MAX_LEN);
        self
    }

    pub fn state(&self) -> &State {
        &self.now
    }

    /// Selecting is no step of its own.
    pub fn select(&mut self, range: Range<usize>) {
        let end = range.end.min(self.now.len());
        self.now.selection = range.start.min(end)..end;
    }

    /// The loop as the user sets it.  It is part of the state that a later step
    /// goes back to, but no step of its own.
    pub fn set_loop(&mut self, range: Option<Range<usize>>) {
        self.now.loop_range = range;
    }

    /// The sound was saved with this loop.  What an older step was saved with is
    /// no longer in the file.
    pub fn mark_saved(&mut self, range: Option<Range<usize>>) {
        for (_, state) in self.undo.iter_mut().chain(&mut self.redo) {
            state.saved_loop = state.opened_loop.clone();
        }
        self.now.saved_loop = range;
    }

    /// The step that [`Editor::undo`] takes back.
    pub fn undo_name(&self) -> Option<&'static str> {
        self.undo.last().map(|s| s.0)
    }

    pub fn redo_name(&self) -> Option<&'static str> {
        self.redo.last().map(|s| s.0)
    }

    /// Go back to the samples, the rate, the loop and the selection before the
    /// last step.
    pub fn undo(&mut self) -> Option<&'static str> {
        let (name, old) = self.undo.pop()?;
        self.redo.push((name, std::mem::replace(&mut self.now, old)));
        Some(name)
    }

    pub fn redo(&mut self) -> Option<&'static str> {
        let (name, new) = self.redo.pop()?;
        self.undo.push((name, std::mem::replace(&mut self.now, new)));
        Some(name)
    }

    /// Make a new state the current one, as a step that can be undone.
    pub fn apply(&mut self, name: &'static str, new: State) {
        self.undo.push((name, std::mem::replace(&mut self.now, new)));
        self.redo.clear();
        let mut size: usize = self.undo.iter().map(|(_, s)| s.bytes()).sum();
        // The last step can always be undone.
        while size > self.limit && self.undo.len() > 1 {
            size -= self.undo.remove(0).1.bytes();
        }
    }

    pub fn copy(&self) -> Result<Clip, EditError> {
        let part = self.selected()?;
        Ok(Clip { channels: self.now.channels.iter().map(|c| c[part.clone()].to_vec()).collect(), rate: self.now.rate })
    }

    pub fn cut(&mut self) -> Result<(Clip, LoopChange), EditError> {
        let clip = self.copy()?;
        Ok((clip, self.remove("Cut")?))
    }

    pub fn delete(&mut self) -> Result<LoopChange, EditError> {
        self.remove("Delete")
    }

    /// Put a clip in the place of the selection, or at the cursor.  One channel
    /// goes to both sides of a stereo sound; stereo becomes the middle of both in
    /// a mono sound.
    pub fn paste(&mut self, clip: &Clip) -> Result<LoopChange, EditError> {
        if clip.channels.is_empty() || clip.channels.iter().any(|c| c.len() != clip.channels[0].len()) {
            return Err(EditError::BadClip);
        }
        if clip.rate != self.now.rate {
            return Err(EditError::OtherRate { clip: clip.rate, sound: self.now.rate });
        }
        // Before the clip is copied: it can be large.
        self.check_len(self.now.selection.len(), clip.channels[0].len())?;
        let new = match (clip.channels.len(), self.now.channels.len()) {
            (a, b) if a == b => clip.channels.clone(),
            (1, b) => vec![clip.channels[0].clone(); b],
            (_, b) => vec![middle(&clip.channels); b],
        };
        self.replace("Paste", self.now.selection.clone(), new)
    }

    /// Put silence in the place of the selection, or at the cursor.
    pub fn insert_silence(&mut self, samples: usize) -> Result<LoopChange, EditError> {
        self.check_len(self.now.selection.len(), samples)?;
        self.replace("Insert silence", self.now.selection.clone(), vec![vec![0; samples]; self.now.channels.len()])
    }

    /// Keep only the selection.  With everything selected nothing changes, and
    /// there is no step to undo.
    pub fn trim(&mut self) -> Result<LoopChange, EditError> {
        let part = self.selected()?;
        if part == (0..self.now.len()) {
            return Ok(LoopChange::Kept);
        }
        let channels = self.now.channels.iter().map(|c| c[part.clone()].to_vec()).collect();
        let (loop_range, change) = trimmed_loop(self.now.loop_range.as_ref(), &part);
        let opened_loop = trimmed_loop(self.now.opened_loop.as_ref(), &part).0;
        let saved_loop = trimmed_loop(self.now.saved_loop.as_ref(), &part).0;
        let kept = |old: &[Piece]| old.iter().filter_map(|p| p.within(part.clone())).map(|p| Piece { at: p.at - part.start, ..p }).collect();
        let (pieces, places) = (kept(&self.now.pieces), kept(&self.now.places));
        let treated = self.now.treated.iter().map(|r| r.start.max(part.start)..r.end.min(part.end)).filter(|r| !r.is_empty());
        let treated = treated.map(|r| r.start - part.start..r.end - part.start).collect();
        let selection = 0..part.len();
        self.apply("Trim", State { channels: Arc::new(channels), rate: self.now.rate, loop_range, opened_loop, saved_loop, pieces, places, treated, selection });
        Ok(change)
    }

    /// Whether the sound can have `added` samples in the place of `removed` ones.
    /// Ask before the new samples are made.
    fn check_len(&self, removed: usize, added: usize) -> Result<(), EditError> {
        match (self.now.len() - removed).checked_add(added) {
            Some(0) => Err(EditError::NothingLeft),
            Some(len) if len <= self.max_len => Ok(()),
            _ => Err(EditError::TooLong),
        }
    }

    fn selected(&self) -> Result<Range<usize>, EditError> {
        Some(self.now.selection.clone()).filter(|s| !s.is_empty()).ok_or(EditError::NothingSelected)
    }

    fn remove(&mut self, name: &'static str) -> Result<LoopChange, EditError> {
        let part = self.selected()?;
        self.replace(name, part, vec![Vec::new(); self.now.channels.len()])
    }

    /// Put `new`, one list per channel, in the place of `part` and select it.
    fn replace(&mut self, name: &'static str, part: Range<usize>, new: Vec<Vec<i16>>) -> Result<LoopChange, EditError> {
        let added = new[0].len();
        self.check_len(part.len(), added)?;
        let channels = self.now.channels.iter().zip(&new).map(|(old, new)| [&old[..part.start], new, &old[part.end..]].concat()).collect();
        let (loop_range, change) = moved_loop(self.now.loop_range.as_ref(), &part, added);
        let opened_loop = moved_loop(self.now.opened_loop.as_ref(), &part, added).0;
        let saved_loop = moved_loop(self.now.saved_loop.as_ref(), &part, added).0;
        let pieces = moved_pieces(&self.now.pieces, &part, added);
        let places = moved_pieces(&self.now.places, &part, added);
        let treated = moved_ranges(&self.now.treated, &part, added);
        let selection = part.start..part.start + added;
        self.apply(name, State { channels: Arc::new(channels), rate: self.now.rate, loop_range, opened_loop, saved_loop, pieces, places, treated, selection });
        Ok(change)
    }
}

fn middle(channels: &[Vec<i16>]) -> Vec<i16> {
    let count = channels.len() as i32;
    (0..channels[0].len()).map(|i| (channels.iter().map(|c| i32::from(c[i])).sum::<i32>() / count) as i16).collect()
}

/// The pieces after `added` samples took the place of `part`.
fn moved_pieces(old: &[Piece], part: &Range<usize>, added: usize) -> Vec<Piece> {
    let mut new: Vec<Piece> = Vec::with_capacity(old.len() + 1);
    let behind = |p: Piece| Piece { at: p.at - part.len() + added, ..p };
    for piece in old.iter().flat_map(|p| [p.within(0..part.start), p.within(part.end..usize::MAX).map(behind)]).flatten() {
        match new.last_mut() {
            // What was between them is gone again.
            Some(last) if last.at + last.len == piece.at && last.from + last.len == piece.from => last.len += piece.len,
            _ => new.push(piece),
        }
    }
    new
}

/// The ranges after `added` samples took the place of `part`.
fn moved_ranges(old: &[Range<usize>], part: &Range<usize>, added: usize) -> Vec<Range<usize>> {
    let behind = |place: usize| place - part.len() + added;
    let sides = old.iter().flat_map(|r| [r.start..r.end.min(part.start), behind(r.start.max(part.end))..behind(r.end.max(part.end))]);
    sides.filter(|r| r.start < r.end).collect()
}

/// Where a loop is when only `part` is kept.
fn trimmed_loop(old: Option<&Range<usize>>, part: &Range<usize>) -> (Option<Range<usize>>, LoopChange) {
    let Some(old) = old else { return (None, LoopChange::Kept) };
    let (start, end) = (old.start.max(part.start), old.end.min(part.end));
    if start >= end {
        return (None, LoopChange::Removed);
    }
    let change = if (start..end) == *old { LoopChange::Kept } else { LoopChange::Changed };
    (Some(start - part.start..end - part.start), change)
}

/// Where a loop is after `added` samples took the place of `part`.  What is put
/// in at an end of the loop is outside of it.
fn moved_loop(old: Option<&Range<usize>>, part: &Range<usize>, added: usize) -> (Option<Range<usize>>, LoopChange) {
    let Some(old) = old else { return (None, LoopChange::Kept) };
    let behind = |place: usize| place - part.len() + added;
    if part.end <= old.start {
        return (Some(behind(old.start)..behind(old.end)), LoopChange::Kept);
    }
    if part.start >= old.end {
        return (Some(old.clone()), LoopChange::Kept);
    }
    // An end inside the replaced part goes to its border, outside the new samples.
    let start = if part.start <= old.start { part.start + added } else { old.start };
    let end = if part.end >= old.end { part.start } else { behind(old.end) };
    if start >= end {
        return (None, LoopChange::Removed);
    }
    (Some(start..end), LoopChange::Changed)
}
