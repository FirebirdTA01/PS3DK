//! Effects that change samples and keep their number.

use std::fmt;
use std::ops::Range;
use std::sync::Arc;

use crate::{middle, moved_pieces, moved_ranges, EditError, Editor, LoopChange, State};

/// The values that [`Effect::Volume`] is meant for, in dB.
pub const VOLUME_DB: std::ops::RangeInclusive<f64> = -60.0..=24.0;
/// The same for [`Effect::Normalize`].
pub const PEAK_DB: std::ops::RangeInclusive<f64> = -60.0..=0.0;

#[derive(Debug, Clone, Copy, PartialEq)]
pub enum Effect {
    /// Louder or quieter by so many dB.
    Volume(f64),
    /// One factor for all channels, so that the loudest sample has this level.
    Normalize(f64),
    /// From silence to the full sound.
    FadeIn,
    /// The mirror of [`Effect::FadeIn`].
    FadeOut,
    Reverse,
    Mute,
    /// Take away the mean of each channel.
    RemoveOffset,
    Invert,
}

/// The name of the step.
impl fmt::Display for Effect {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(self.name())
    }
}

/// What an effect has done.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct Done {
    pub change: LoopChange,
    /// Samples that were too loud and were cut off.
    pub clipped: usize,
}

impl Effect {
    pub fn name(&self) -> &'static str {
        match self {
            Effect::Volume(_) => "Volume",
            Effect::Normalize(_) => "Normalize",
            Effect::FadeIn => "Fade in",
            Effect::FadeOut => "Fade out",
            Effect::Reverse => "Reverse",
            Effect::Mute => "Mute",
            Effect::RemoveOffset => "Remove DC offset",
            Effect::Invert => "Invert",
        }
    }

    /// The new samples of each channel, and how many of them were cut off.
    fn run(&self, parts: &[&[i16]]) -> (Vec<Vec<i16>>, usize) {
        let mut clipped = 0;
        // Every value is calculated once, rounded to the nearest and then limited.
        let mut limit = |value: f64| {
            let value = value.round();
            let limited = value.clamp(f64::from(i16::MIN), f64::from(i16::MAX));
            clipped += usize::from(limited != value);
            limited as i16
        };
        // Multiplied before it is divided: a product of whole numbers is exact, so one
        // half stays one half.
        let mut scale = |by: &dyn Fn(usize) -> f64, over: f64| -> Vec<Vec<i16>> {
            parts.iter().map(|part| part.iter().enumerate().map(|(i, &s)| limit(f64::from(s) * by(i) / over)).collect()).collect()
        };
        let len = parts[0].len();
        let new = match *self {
            Effect::Volume(db) => {
                let by = factor(db);
                scale(&|_| by, 1.0)
            }
            Effect::Normalize(db) => {
                let loudest = parts.iter().flat_map(|part| part.iter()).map(|s| s.unsigned_abs()).max().unwrap_or(0);
                let target = (f64::from(i16::MAX) * factor(db)).round();
                // Silence stays silence.
                scale(&|_| target, f64::from(loudest.max(1)))
            }
            Effect::FadeIn => scale(&|i| i as f64, len as f64),
            Effect::FadeOut => scale(&|i| (len - 1 - i) as f64, len as f64),
            Effect::Reverse => parts.iter().map(|part| part.iter().rev().copied().collect()).collect(),
            Effect::Mute => vec![vec![0; len]; parts.len()],
            Effect::RemoveOffset => {
                let mut without = |part: &&[i16]| {
                    let (sum, len) = (part.iter().map(|&s| i64::from(s)).sum::<i64>(), len as i64);
                    // One half goes towards 0, or the next time would move it back.
                    let mean = sum.signum() * ((2 * sum.abs() + len - 1) / (2 * len));
                    part.iter().map(|&s| limit((i64::from(s) - mean) as f64)).collect()
                };
                parts.iter().map(&mut without).collect()
            }
            // The lowest value has no opposite; it becomes the highest.
            Effect::Invert => parts.iter().map(|part| part.iter().map(|s| s.saturating_neg()).collect()).collect(),
        };
        (new, clipped)
    }
}

fn factor(db: f64) -> f64 {
    10f64.powf(db / 20.0)
}

/// The level of the loudest of all samples from `lowest` to `highest` in dB, 0 for
/// the loudest that there is.  Silence has none.
pub fn level(lowest: i16, highest: i16) -> Option<f64> {
    let loudest = lowest.unsigned_abs().max(highest.unsigned_abs());
    (loudest > 0).then(|| 20.0 * (f64::from(loudest) / 32768.0).log10())
}

/// Whether [`Effect::Volume`] cuts off some of these samples.
pub fn clips(lowest: i16, highest: i16, db: f64) -> bool {
    [lowest, highest].iter().any(|&s| {
        let value = (f64::from(s) * factor(db)).round();
        value > f64::from(i16::MAX) || value < f64::from(i16::MIN)
    })
}

/// The loudest volume in tenths of a dB that cuts nothing off.  Silence has none.
pub fn loudest_volume(lowest: i16, highest: i16) -> Option<f64> {
    level(lowest, highest)?;
    // 0 dB always fits.
    let most = (*VOLUME_DB.end() * 10.0) as i32;
    (0..=most).rev().map(|tenths| f64::from(tenths) / 10.0).find(|&db| !clips(lowest, highest, db))
}

impl Editor {
    /// Change the selected samples, or all when nothing is selected.  Gives `None`
    /// when no sample would change; then there is no step to undo.
    pub fn apply_effect(&mut self, effect: Effect, may_clip: bool) -> Result<Option<Done>, EditError> {
        let now = self.state();
        let part = if now.selection.is_empty() { 0..now.len() } else { now.selection.clone() };
        if part.is_empty() {
            return Ok(None);
        }
        let parts: Vec<&[i16]> = now.channels.iter().map(|c| &c[part.clone()]).collect();
        let (new, clipped) = effect.run(&parts);
        if clipped > 0 && !may_clip {
            return Err(EditError::TooLoud(clipped));
        }
        let Some(changed) = changed(&parts, &new).map(|r| part.start + r.start..part.start + r.end) else { return Ok(None) };
        // Reversed samples are at the mirrored place.  What changes is as far from
        // both ends of the part, so its middle is the middle of the part.
        let mirrored = |r: Range<usize>| changed.start + changed.end - r.end..changed.start + changed.end - r.start;
        let made_of = match effect {
            Effect::Mute => Vec::new(),
            Effect::Reverse => opened(now, &changed).into_iter().map(mirrored).collect(),
            _ => opened(now, &changed),
        };
        // Silence is new, also where an effect had left a 0 before.
        let gone = if effect == Effect::Mute { &part } else { &changed };
        let change = self.put(effect.name(), &part, &new, &changed, gone, made_of);
        Ok(Some(Done { change, clipped }))
    }

    /// Let the last `count` samples of the loop go over into those before its start.
    /// The jump back then goes on as the sound does.  Gives `None` when no sample
    /// would change.
    pub fn crossfade_loop(&mut self, count: usize) -> Result<Option<LoopChange>, EditError> {
        let now = self.state();
        let Some(range) = now.loop_range.clone().filter(|r| r.start < r.end && r.end <= now.len()) else { return Err(EditError::NoLoop) };
        let most = longest_crossfade(&range);
        if count == 0 || count > most {
            return Err(EditError::CrossfadeLength { count, most });
        }
        let (before, part) = (range.start - count..range.start, range.end - count..range.end);
        // The last sample is the one before the start.  Between two values, so nothing clips.
        let mix = |old: i16, new: i16, i: usize| {
            let sum = i64::from(old) * (count - 1 - i) as i64 + i64::from(new) * (i + 1) as i64;
            (sum as f64 / count as f64).round() as i16
        };
        let new: Vec<Vec<i16>> = now.channels.iter().map(|c| c[part.clone()].iter().zip(&c[before.clone()]).enumerate().map(|(i, (&a, &b))| mix(a, b, i)).collect()).collect();
        let parts: Vec<&[i16]> = now.channels.iter().map(|c| &c[part.clone()]).collect();
        let Some(changed) = changed(&parts, &new).map(|r| part.start + r.start..part.start + r.end) else { return Ok(None) };
        // Every new sample is made of two old ones, only the last one is a copy of the
        // one before the start.
        let by = range.end - range.start;
        let others = opened(now, &(changed.start - by..changed.end - by)).into_iter().map(|r| r.start + by..r.end + by);
        let old = changed.start..changed.end.min(range.end - 1);
        let made_of = opened(now, &old).into_iter().chain(others).collect();
        Ok(Some(self.put("Crossfade", &part, &new, &changed, &changed, made_of)))
    }

    /// One channel, the middle of both.  Gives `None` when there is only one.
    pub fn to_mono(&mut self) -> Option<LoopChange> {
        let now = self.state();
        if now.channels.len() < 2 {
            return None;
        }
        let treated = opened(now, &(0..now.len()));
        // Even with equal sides it is no longer what the opened file holds.
        let new = State { channels: Arc::new(vec![middle(&now.channels)]), pieces: Vec::new(), treated, ..now.clone() };
        self.apply("Stereo to mono", new);
        Some(LoopChange::Kept)
    }

    /// Put `new` in the place of `part`, as a step.  Only `changed` differs.  The old
    /// marks in `gone` go, and `made_of` are the places that now hold changed samples
    /// of the opened sound.
    fn put(&mut self, name: &'static str, part: &Range<usize>, new: &[Vec<i16>], changed: &Range<usize>, gone: &Range<usize>, made_of: Vec<Range<usize>>) -> LoopChange {
        let now = self.state();
        let channels = now.channels.iter().zip(new).map(|(old, new)| [&old[..part.start], new, &old[part.end..]].concat()).collect();
        let treated = joined(moved_ranges(&now.treated, gone, gone.len()).into_iter().chain(made_of).collect());
        let change = if now.loop_range.as_ref().is_some_and(|r| common(r, changed).is_some()) { LoopChange::Changed } else { LoopChange::Kept };
        let pieces = moved_pieces(&now.pieces, changed, changed.len());
        let new = State { channels: Arc::new(channels), pieces, treated, ..now.clone() };
        self.apply(name, new);
        change
    }
}

/// The most samples that [`Editor::crossfade_loop`] can take: they must be there
/// before the start and inside of the loop.
pub fn longest_crossfade(range: &Range<usize>) -> usize {
    range.start.min(range.len())
}

/// The places in `part` that hold samples of the opened sound, changed or not.
pub(crate) fn opened(now: &State, part: &Range<usize>) -> Vec<Range<usize>> {
    let pieces = now.pieces.iter().filter_map(|p| p.within(part.clone())).map(|p| p.at..p.at + p.len);
    joined(pieces.chain(now.treated.iter().filter_map(|r| common(r, part))).collect())
}

/// From the first to the last sample that differs in any channel.
fn changed(old: &[&[i16]], new: &[Vec<i16>]) -> Option<Range<usize>> {
    let sides = || old.iter().zip(new);
    let first = sides().filter_map(|(a, b)| a.iter().zip(b).position(|(a, b)| a != b)).min()?;
    let last = sides().filter_map(|(a, b)| a.iter().zip(b).rposition(|(a, b)| a != b)).max()?;
    Some(first..last + 1)
}

fn common(a: &Range<usize>, b: &Range<usize>) -> Option<Range<usize>> {
    let both = a.start.max(b.start)..a.end.min(b.end);
    (!both.is_empty()).then_some(both)
}

pub(crate) fn joined(mut ranges: Vec<Range<usize>>) -> Vec<Range<usize>> {
    ranges.sort_by_key(|r| r.start);
    let mut new: Vec<Range<usize>> = Vec::with_capacity(ranges.len());
    for range in ranges {
        match new.last_mut() {
            Some(last) if range.start <= last.end => last.end = last.end.max(range.end),
            _ => new.push(range),
        }
    }
    new
}
