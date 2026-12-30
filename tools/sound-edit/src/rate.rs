//! Another sample rate: the same sound with more or fewer samples.

use std::f64::consts::PI;
use std::ops::Range;
use std::sync::Arc;

use crate::effects::{joined, opened};
use crate::{Done, EditError, Editor, LoopChange, State};

/// Samples of the lower rate that count on each side of a new one.
const SIDE: usize = 60;
/// Values of the filter for each of them; between two it is a straight line.
const STEPS: usize = 512;
/// The middle of the edge, as a part of half the lower rate.  The edge goes from
/// 0.9 to 1.
const EDGE: f64 = 0.95;
/// The shape of the Kaiser window: about 88 dB, more would make the edge wider.
const SHAPE: f64 = 9.0;
/// How many times as high the higher of the two rates can be.  The filter grows with it.
pub const MAX_RATE_FACTOR: u32 = 400;
/// Weights that are kept: 8 MB.
const MOST_KNOWN: u64 = 1 << 20;

/// One side of a sinc in a Kaiser window.
struct Filter(Vec<f64>);

impl Filter {
    fn new() -> Filter {
        let value = |i: usize| {
            let x = i as f64 / STEPS as f64;
            let part = 1.0 - (x / SIDE as f64).powi(2);
            let angle = PI * EDGE * x;
            let sinc = if i == 0 { 1.0 } else { angle.sin() / angle };
            if part < 0.0 { 0.0 } else { sinc * bessel(SHAPE * part.sqrt()) }
        };
        // Two more, so that there is always a next one.
        Filter((0..SIDE * STEPS + 2).map(value).collect())
    }

    /// `distance` is in samples of the lower rate.
    fn at(&self, distance: f64) -> f64 {
        let place = distance * STEPS as f64;
        let i = place as usize;
        if i > SIDE * STEPS {
            return 0.0;
        }
        self.0[i] + (place - i as f64) * (self.0[i + 1] - self.0[i])
    }
}

/// The modified Bessel function I0.
fn bessel(x: f64) -> f64 {
    let (mut sum, mut term, mut k) = (1.0, 1.0, 1.0);
    while term > sum * 1e-17 {
        term *= (x / 2.0 / k).powi(2);
        sum += term;
        k += 1.0;
    }
    sum
}

/// The rates as the smallest whole numbers: new and old.
fn ratio(new: u32, old: u32) -> (u64, u64) {
    let (mut a, mut b) = (u64::from(new), u64::from(old));
    while b > 0 {
        (a, b) = (b, a % b);
    }
    (u64::from(new) / a, u64::from(old) / a)
}

/// How many old samples count on each side of a new one.
fn reach((new, old): (u64, u64)) -> usize {
    (SIDE as u64 * old.max(new)).div_ceil(new) as usize
}

/// The weights of the old samples from `reach` before a place on, when the new
/// sample is `part` of a sample behind it.  Their sum is 1.
fn weights(filter: &Filter, part: f64, reach: usize, narrow: f64) -> Vec<f64> {
    let all: Vec<f64> = (0..2 * reach + 2).map(|i| filter.at((i as f64 - reach as f64 - part).abs() * narrow)).collect();
    let sum: f64 = all.iter().sum();
    all.iter().map(|w| w / sum).collect()
}

/// Four sums at a time are much faster than one.
fn dot(weights: &[f64], samples: &[i16]) -> f64 {
    let (w, s) = (weights.chunks_exact(4), samples.chunks_exact(4));
    let rest: f64 = w.remainder().iter().zip(s.remainder()).map(|(w, &s)| w * f64::from(s)).sum();
    let mut sums = [0.0; 4];
    for (w, s) in w.zip(s) {
        for i in 0..4 {
            sums[i] += w[i] * f64::from(s[i]);
        }
    }
    sums.iter().sum::<f64>() + rest
}

/// `len` new samples of each channel, and how many of them were cut off.
fn convert(channels: &[Vec<i16>], (new, old): (u64, u64), len: usize) -> (Vec<Vec<i16>>, usize) {
    let filter = Filter::new();
    let narrow = (new as f64 / old as f64).min(1.0);
    let reach = reach((new, old));
    let count = 2 * reach + 2;
    let at = |part: u64| weights(&filter, part as f64 / new as f64, reach, narrow);
    // The same few places between two samples come again and again.
    let known: Vec<Vec<f64>> = if new * count as u64 <= MOST_KNOWN { (0..new).map(at).collect() } else { Vec::new() };
    // Not `vec![...; n]`: a copy of an empty one has no room.
    let mut out: Vec<Vec<i16>> = channels.iter().map(|_| Vec::with_capacity(len)).collect();
    let mut edge = vec![0; count];
    let mut clipped = 0;
    for i in 0..len as u64 {
        // The place in the old samples, exact also at the end of a long sound.
        let (whole, part) = ((i * old / new) as usize, i * old % new);
        let own;
        let weights = match known.get(part as usize) {
            Some(weights) => weights,
            None => {
                own = at(part);
                &own
            }
        };
        for (old, out) in channels.iter().zip(&mut out) {
            let near = match whole.checked_sub(reach).and_then(|start| old.get(start..start + count)) {
                Some(near) => near,
                None => {
                    // Before the first and behind the last sample the sound stays as it is there.
                    for (k, sample) in edge.iter_mut().enumerate() {
                        *sample = old[(whole + k).saturating_sub(reach).min(old.len() - 1)];
                    }
                    &edge
                }
            };
            let value = dot(weights, near).round();
            let limited = value.clamp(f64::from(i16::MIN), f64::from(i16::MAX));
            clipped += usize::from(limited != value);
            out.push(limited as i16);
        }
    }
    (out, clipped)
}

/// Where a loop is at another rate.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct RatedLoop {
    /// `None` when both ends would be the same block.
    pub range: Option<Range<usize>>,
    /// Both ends are at exactly the same time as before.
    pub exact: bool,
}

/// Both ends of a loop in a sound of `len` samples go to the nearest multiple of
/// `block` that the new sound has.  Nothing is left when both are the same one, and for
/// a rate or a block of 0.
pub fn rated_loop(range: &Range<usize>, len: usize, old: u32, rate: u32, block: usize) -> RatedLoop {
    if old == 0 || rate == 0 || block == 0 {
        return RatedLoop { range: None, exact: false };
    }
    let (new, old) = ratio(rate, old);
    let (step, last) = (old * block as u64, rated_len(len, (new, old)) / block);
    let place = |place: usize| ((2 * place as u64 * new + step) / (2 * step)).min(last as u64) as usize * block;
    let scaled = place(range.start)..place(range.end);
    let same = |a: usize, b: usize| a as u64 * new == b as u64 * old;
    RatedLoop { exact: same(range.start, scaled.start) && same(range.end, scaled.end), range: Some(scaled).filter(|r| !r.is_empty()) }
}

/// Rounded up, so that the last sample is still in the new sound.
fn rated_len(len: usize, (new, old): (u64, u64)) -> usize {
    (len as u64 * new).div_ceil(old) as usize
}

/// A change of the rate that can run beside the editor.
pub struct Rating {
    channels: Arc<Vec<Vec<i16>>>,
    rates: (u32, u32),
    len: usize,
}

/// The samples at the new rate, for [`Editor::put_rated`].
pub struct Rated {
    from: Rating,
    channels: Vec<Vec<i16>>,
    clipped: usize,
}

impl Rating {
    /// This takes seconds for a long sound.
    pub fn run(self) -> Rated {
        let (channels, clipped) = convert(&self.channels, ratio(self.rates.0, self.rates.1), self.len);
        Rated { from: self, channels, clipped }
    }
}

impl Editor {
    /// Prepare another rate for the whole sound.  Gives `None` when it has this rate.
    /// Nothing is reserved yet when it is refused.
    pub fn start_rate(&self, rate: u32) -> Result<Option<Rating>, EditError> {
        let now = self.state();
        if rate == now.rate || now.is_empty() {
            return Ok(None);
        }
        let (low, high) = (rate.min(now.rate), rate.max(now.rate));
        // This holds also for a rate of 0.
        if high > low.saturating_mul(MAX_RATE_FACTOR) {
            return Err(EditError::RateFactor { from: now.rate, to: rate });
        }
        let len = rated_len(now.len(), ratio(rate, now.rate));
        if len > self.max_len {
            return Err(EditError::TooLong);
        }
        Ok(Some(Rating { channels: now.channels.clone(), rates: (rate, now.rate), len }))
    }

    /// [`Self::start_rate`] and [`Self::put_rated`] in one go.
    pub fn change_rate(&mut self, rate: u32, block: usize, may_clip: bool) -> Result<Option<Done>, EditError> {
        if block == 0 {
            return Err(EditError::NoBlock);
        }
        match self.start_rate(rate)? {
            Some(rating) => self.put_rated(rating.run(), block, may_clip),
            None => Ok(None),
        }
    }

    /// Take the sound at its new rate.  It sounds the same, but keeps only what is
    /// below half of the lower rate.  The first sample stays the first, and the ends of
    /// the loop go to multiples of `block`, see [`rated_loop`].  Gives `None` when it
    /// was made from other samples than those that are here now.
    pub fn put_rated(&mut self, rated: Rated, block: usize, may_clip: bool) -> Result<Option<Done>, EditError> {
        let now = self.state();
        let Rated { from: Rating { channels: from, rates: (rate, old_rate), len }, channels, clipped } = rated;
        if !Arc::ptr_eq(&from, &now.channels) || old_rate != now.rate {
            return Ok(None);
        }
        if block == 0 {
            return Err(EditError::NoBlock);
        }
        // The limit can be another one since the start.
        if len > self.max_len {
            return Err(EditError::TooLong);
        }
        if clipped > 0 && !may_clip {
            return Err(EditError::TooLoud(clipped));
        }
        let (new, old) = ratio(rate, old_rate);
        // To the nearest sample.
        let place = |old_place: usize| (((2 * old_place as u64 * new + old) / (2 * old)) as usize).min(len);
        let moved = |range: &Option<Range<usize>>| range.as_ref().and_then(|r| rated_loop(r, now.len(), now.rate, rate, block).range);
        let loop_range = moved(&now.loop_range);
        let change = if now.loop_range.is_some() && loop_range.is_none() { LoopChange::Removed } else { LoopChange::Kept };
        // Every sample is new, and made of samples of the opened sound as far as the
        // filter reaches them.
        let reach = reach((new, old));
        let treated = opened(now, &(0..now.len())).into_iter().map(|r| {
            let (start, end) = (r.start.saturating_sub(reach) as u64 * new / old, ((r.end + reach) as u64 * new).div_ceil(old));
            start as usize..(end as usize).min(len)
        });
        let state = State {
            channels: Arc::new(channels),
            rate,
            loop_range,
            opened_loop: moved(&now.opened_loop),
            saved_loop: moved(&now.saved_loop),
            pieces: Vec::new(),
            places: Vec::new(),
            treated: joined(treated.collect()),
            selection: place(now.selection.start)..place(now.selection.end),
        };
        self.apply("Sample rate", state);
        Ok(Some(Done { change, clipped }))
    }
}

/// Fit a loop in interleaved PCM to an exact number of frames. The loop
/// starts on the first input frame of the loop. Before it use the same
/// ratio and pad on the left. No sample after the loop is read.
/// Returns None for invalid ranges, unsupported ratios or an oversized result.
pub fn resample_loop(samples: &[i16], channels: usize, from: Range<usize>, to: Range<usize>) -> Option<Vec<i16>> {
    if channels == 0 || samples.len() % channels != 0 || from.end > samples.len() / channels
        || from.is_empty() || to.is_empty()
    {
        return None;
    }
    let (new, old) = ratio(to.len().try_into().ok()?, from.len().try_into().ok()?);
    if new.max(old) > u64::from(MAX_RATE_FACTOR) * new.min(old) {
        return None;
    }
    let intro = (from.start as u128 * u128::from(new)).div_ceil(u128::from(old));
    let pad = to.start.checked_sub(usize::try_from(intro).ok()?)?;
    let mut out = Vec::new();
    out.try_reserve_exact(to.end.checked_mul(channels)?).ok()?;
    out.resize(pad * channels, 0);
    if new == old {
        out.extend_from_slice(&samples[..from.end * channels]);
        return Some(out);
    }

    let filter = Filter::new();
    let narrow = (new as f64 / old as f64).min(1.0);
    let reach = reach((new, old));
    let count = 2 * reach + 2;
    let mut edge = vec![0; count];
    let at = |part: u64| weights(&filter, part as f64 / new as f64, reach, narrow);
    let known: Vec<_> = if new * count as u64 <= MOST_KNOWN { (0..new).map(at).collect() } else { Vec::new() };
    for i in pad..to.end {
        // Negative positions before the loop need floor division as well.
        let phase = (i as i128 - to.start as i128) * i128::from(old);
        let whole = phase.div_euclid(i128::from(new));
        let part = phase.rem_euclid(i128::from(new)) as u64;
        let own;
        let weights = match known.get(part as usize) {
            Some(w) => w,
            None => { own = at(part); &own }
        };
        for ch in 0..channels {
            for (k, sample) in edge.iter_mut().enumerate() {
                let p = whole + k as i128 - reach as i128;
                let index = if i < to.start && p < 0 {
                    from.start as i128 + p
                } else {
                    from.start as i128 + p.rem_euclid(from.len() as i128)
                };
                *sample = if index < 0 { 0 } else { samples[index as usize * channels + ch] };
            }
            out.push(dot(weights, &edge).round() as i16);
        }
    }
    Some(out)
}
