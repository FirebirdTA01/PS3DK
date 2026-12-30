//! PCM input and the encoding choices shared by the command line and the editor.
use std::path::{Path, PathBuf};

use project_file::VagLoop;
use crate::{
    encode_vag, encode_vag_channel, nearest_loop_ranges, parse_sound, PcmSound, StoredLoop, VagError,
};

fn format_ranges(ranges: &[(u64, u64)]) -> String {
    match ranges {
        [] => String::new(),
        [(s, e)] => format!("{s}:{e}"),
        [(s1, e1), (s2, e2)] => format!("{s1}:{e1} or {s2}:{e2}"),
        many => many.iter().map(|(s, e)| format!("{s}:{e}")).collect::<Vec<_>>().join(", "),
    }
}

fn validate_loop_range(start: u64, end: u64, frames: u64, exact: bool) -> Result<(u64, u64), String> {
    if frames < 28 {
        return Err(format!(
            "the sound is shorter than 28 samples ({frames} samples); a loop needs at least 28 samples (one block)"
        ));
    }
    if end <= start {
        let near = nearest_loop_ranges(start, end, frames);
        return Err(format!(
            "loop END ({end}) must be after START ({start}); nearest valid: {}",
            format_ranges(&near)
        ));
    }
    if end > frames {
        let near = nearest_loop_ranges(start, end, frames);
        return Err(format!(
            "loop END ({end}) is beyond the end of the sound ({frames} samples); nearest valid: {}",
            format_ranges(&near)
        ));
    }
    if !exact && (start % 28 != 0 || end % 28 != 0) {
        let near = nearest_loop_ranges(start, end, frames);
        return Err(format!(
            "loop range {start}:{end} is not a multiple of 28 samples (one block); nearest valid: {}",
            format_ranges(&near)
        ));
    }
    Ok((start, end))
}

pub fn describe_stored_loop(loop_info: &StoredLoop) -> String {
    match loop_info {
        StoredLoop::Forward { start, end, limited_repeats: None } => format!("{start}:{end} (forward)"),
        StoredLoop::Forward { start, end, limited_repeats: Some(n) } => {
            format!("{start}:{end} (forward, {n} repeats)")
        }
        StoredLoop::Unsupported(why) => format!("unsupported ({why})"),
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum LoopOrigin {
    Cli,
    Project,
}

#[derive(Debug, thiserror::Error)]
pub enum EncodeErr {
    #[error("{0}")]
    Io(String),
    #[error("{0}")]
    Format(String),
}

pub fn read_sound(input: &Path) -> Result<PcmSound, EncodeErr> {
    let data = std::fs::read(input)
        .map_err(|e| EncodeErr::Io(format!("cannot read {}: {e}", input.display())))?;
    parse_sound(&data).map_err(|err| match err {
        VagError::Io(e) => EncodeErr::Io(format!("{}: {e}", input.display())),
        e => EncodeErr::Format(format!("{}: {e}", input.display())),
    })
}

/// A stored loop needs an explanation even when the sound can be encoded.
pub enum LoopNote {
    Unused(String),
    Limited(u32),
}

/// Header rate and exclusive sample range after applying the user's choices.
#[derive(Debug, PartialEq, Eq)]
pub struct Resolved {
    pub sample_rate: u32,
    pub loop_range: Option<(u64, u64)>,
}

/// Validate without encoding. The caller displays any notes even if a later check fails.
pub fn resolve_sound(
    input: &Path,
    sound: &PcmSound,
    loop_spec: Option<VagLoop>,
    origin: LoopOrigin,
    rate: Option<u32>,
    note: impl FnMut(LoopNote),
) -> Result<Resolved, EncodeErr> {
    resolve_input(input, sound, loop_spec, origin, rate, false, note)
}

fn resolve_input(
    input: &Path,
    sound: &PcmSound,
    loop_spec: Option<VagLoop>,
    origin: LoopOrigin,
    rate: Option<u32>,
    exact: bool,
    mut note: impl FnMut(LoopNote),
) -> Result<Resolved, EncodeErr> {
    // An empty sound (0 samples) has no sound to encode.
    if sound.samples.is_empty() {
        return Err(EncodeErr::Format(format!("{}: the sound file has no samples", input.display())));
    }

    let channels = sound.channels;
    if !matches!(channels, 1 | 2) || sound.samples.len() % usize::from(channels) != 0 {
        return Err(EncodeErr::Format(format!("{}: invalid PCM channels", input.display())));
    }
    let frames = (sound.samples.len() / usize::from(channels)) as u64;

    let (entry, whole) = match origin {
        LoopOrigin::Cli => ("", "--whole-loop"),
        LoopOrigin::Project => ("\"loop\": ", "\"loop\": \"whole\""),
    };
    let loop_range = match loop_spec {
        Some(VagLoop::Range { start, end }) => Some(
            validate_loop_range(start, end, frames, exact)
                .map_err(|why| EncodeErr::Format(format!("{entry}{why}")))?,
        ),
        Some(VagLoop::Whole) => {
            if frames < 28 {
                return Err(EncodeErr::Format(format!(
                    "{whole} needs at least 28 samples (one block), file has {frames}"
                )));
            }
            if !exact && frames % 28 != 0 {
                let below = (frames / 28) * 28;
                return Err(EncodeErr::Format(format!(
                    "{whole}: sound length {frames} is not a multiple of 28 samples (one block); cut it to {below} samples"
                )));
            }
            Some((0, frames))
        }
        Some(VagLoop::File) => {
            let problem = |why: &str| EncodeErr::Format(format!("{}: {entry}{why}", input.display()));
            let (start, end, repeats) = match &sound.stored_loop {
                None => return Err(problem("no loop stored in file")),
                Some(StoredLoop::Unsupported(why)) => return Err(problem(why)),
                Some(StoredLoop::Forward { start, end, limited_repeats }) => (*start, *end, *limited_repeats),
            };
            let checked = validate_loop_range(start, end, frames, exact).map_err(|why| problem(&why))?;
            if let Some(n) = repeats {
                note(LoopNote::Limited(n));
            }
            Some(checked)
        }
        None => {
            if let Some(stored) = &sound.stored_loop {
                note(LoopNote::Unused(describe_stored_loop(stored)));
            }
            None
        }
        Some(VagLoop::None) => None,
    };

    let sample_rate = rate.unwrap_or(sound.sample_rate);
    // The effective rate must be valid: not 0, and rate * channels * 2 must
    // fit 32 bits.  This covers the file's own rate and --rate / "rate" alike.
    check_rate(input, sample_rate, channels)?;
    Ok(Resolved { sample_rate, loop_range })
}

fn check_rate(input: &Path, sample_rate: u32, channels: u16) -> Result<(), EncodeErr> {
    let valid_rate = sample_rate != 0
        && (sample_rate as u64)
            .checked_mul(channels as u64)
            .and_then(|v| v.checked_mul(2))
            .map(|v| v <= u32::MAX as u64)
            .unwrap_or(false);
    if !valid_rate {
        return Err(EncodeErr::Format(format!(
            "{}: invalid sample rate {sample_rate}",
            input.display()
        )));
    }
    Ok(())
}

/// Encode one file per channel, using the settings accepted by the editor and the CLI.
pub fn encode_sound(
    input: &Path,
    sound: &PcmSound,
    loop_spec: Option<VagLoop>,
    origin: LoopOrigin,
    name: Option<&str>,
    rate: Option<u32>,
    note: impl FnMut(LoopNote),
) -> Result<Vec<Vec<u8>>, EncodeErr> {
    encode_sound_with_channel(input, sound, loop_spec, origin, name, rate, None, note)
}

/// One side of a stereo source.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum ChannelChoice {
    Left,
    Right,
}

/// Encode only the selected side of a stereo file, or all channels for None.
/// Resolve the loop on the original sound so that notes are emitted once per input.
pub fn encode_sound_with_channel(
    input: &Path,
    sound: &PcmSound,
    loop_spec: Option<VagLoop>,
    origin: LoopOrigin,
    name: Option<&str>,
    rate: Option<u32>,
    channel: Option<ChannelChoice>,
    note: impl FnMut(LoopNote),
) -> Result<Vec<Vec<u8>>, EncodeErr> {
    check_channel(input, sound, channel)?;
    let settings = resolve_sound(input, sound, loop_spec, origin, rate, note)?;
    encode_resolved(&sound.samples, sound.channels, settings, name, channel)
}

fn check_channel(input: &Path, sound: &PcmSound, channel: Option<ChannelChoice>) -> Result<(), EncodeErr> {
    if channel.is_some() && sound.channels != 2 {
        return Err(EncodeErr::Format(format!(
            "{}: --channel requires a stereo input (file has {} channel)",
            input.display(),
            sound.channels
        )));
    }
    Ok(())
}

fn encode_resolved(
    samples: &[i16],
    channels: u16,
    Resolved { sample_rate, loop_range }: Resolved,
    name: Option<&str>,
    channel: Option<ChannelChoice>,
) -> Result<Vec<Vec<u8>>, EncodeErr> {
    let name_str = name.unwrap_or_default();

    let encoded = match channel {
        Some(side) => {
            let index = match side {
                ChannelChoice::Left => 0,
                ChannelChoice::Right => 1,
            };
            let samples: Vec<i16> = samples.chunks_exact(2).map(|pair| pair[index]).collect();
            encode_vag_channel(&samples, sample_rate, name_str, loop_range).map(|v| vec![v])
        }
        None => encode_vag(samples, channels, sample_rate, name_str, loop_range),
    };
    match encoded {
        Ok(v) => Ok(v),
        Err(VagError::LoopNotBlockAligned(_, _)) => Err(EncodeErr::Format(
            "loop range is not a multiple of 28 samples (one block)".into(),
        )),
        Err(VagError::InvalidLoop(_, _)) => Err(EncodeErr::Format("invalid loop range".into())),
        Err(err @ (VagError::IncompleteData(_, _) | VagError::InvalidRate(_))) => {
            Err(EncodeErr::Format(format!("{err}")))
        }
        Err(e) => Err(EncodeErr::Io(format!("{e}"))),
    }
}

/// The path for a stereo channel file: OUT_L.vag or OUT_R.vag, replacing the
/// extension of the given output path.
pub fn stereo_path(output: &Path, channel: &str) -> PathBuf {
    // Replace the extension with _L or _R.
    if let Some(stem) = output.file_stem() {
        let mut s = stem.to_os_string();
        s.push(format!("_{channel}"));
        s.push(".vag");
        if let Some(parent) = output.parent() {
            return parent.join(s);
        }
        return PathBuf::from(s);
    }
    output.to_path_buf()
}

/// The project stores one base name, even when it builds a stereo pair.
pub fn output_names(output: &str, channels: u16) -> Vec<String> {
    if channels == 2 {
        ["L", "R"].into_iter()
            .map(|side| {
                // Path::join inserts a native separator. Project names use / on every host.
                let name = stereo_path(Path::new(output), side).to_string_lossy().into_owned();
                #[cfg(windows)]
                let name = name.replace('\\', "/");
                name
            })
            .collect()
    } else {
        vec![output.to_owned()]
    }
}

/// One fit for the input. Both ranges are in frames per channel with an exclusive end.
#[derive(Debug)]
pub struct LoopFit {
    pub source: (u64, u64),
    pub target: (u64, u64),
    pub input_rate: u32,
    pub rate: u32,
    pub cents: f64,
    pub padding: u64,
    pub omitted: u64,
}

impl std::fmt::Display for LoopFit {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        write!(f, "{} -> {} Hz, [{}, {}) -> [{}, {}), {} leading silent frames, {} omitted after loop, {:+.4} cents",
            self.input_rate, self.rate, self.source.0, self.source.1, self.target.0, self.target.1,
            self.padding, self.omitted, self.cents)?;
        if self.input_rate <= 48000 && self.rate > 48000 {
            write!(f, " (players with a 48000 Hz limit cannot use this rate)")?;
        }
        Ok(())
    }
}

fn fit_loop((start, end): (u64, u64), frames: u64, input_rate: u32) -> Result<LoopFit, EncodeErr> {
    let length = end - start;
    if length < 28 {
        return Err(EncodeErr::Format(format!("a loop needs at least 28 samples, got {length}")));
    }
    let below = length / 28 * 28;
    let above = below + 28;
    let fitted = if length - below < above - length { below } else { above };
    if fitted.abs_diff(length) * 20 > length {
        let rounds = (2..=28).find(|n| n * (length % 28) % 28 == 0).unwrap();
        return Err(EncodeErr::Format(format!(
            "fitting {length} frames would change the rate by more than 5% (nearest lengths {below} and {above}). Repeat the loop {rounds} times in the source to fit without resampling"
        )));
    }
    // Keep the sampling grid independent of rounding to whole Hz.
    let scaled = u128::from(input_rate) * u128::from(fitted);
    let rate = u32::try_from((scaled + u128::from(length / 2)) / u128::from(length))
        .map_err(|_| EncodeErr::Format("loop rate exceeds the VAG header".into()))?;
    let cents = 1200.0 * (f64::from(rate) * length as f64 / scaled as f64).log2();
    if cents.abs() > 1.0 {
        return Err(EncodeErr::Format(format!(
            "rounding the loop rate to {rate} Hz changes pitch by {cents:.3} cents (limit 1 cent)"
        )));
    }
    let intro = (u128::from(start) * u128::from(fitted)).div_ceil(u128::from(length));
    let first = intro.next_multiple_of(28);
    let last = first + u128::from(fitted);
    if (last / 28 + 1) * 16 > u128::from(u32::MAX) || last > usize::MAX as u128 {
        return Err(EncodeErr::Format("fitted loop is too large for a VAG file".into()));
    }
    Ok(LoopFit {
        source: (start, end), target: (first as u64, last as u64), input_rate, rate, cents,
        padding: (first - intro) as u64, omitted: frames - end,
    })
}

/// Fit an explicit, stored or whole loop without changing the ordinary encoder.
pub fn encode_exact_loop(
    input: &Path,
    sound: &PcmSound,
    spec: VagLoop,
    name: Option<&str>,
    channel: Option<ChannelChoice>,
    note: impl FnMut(LoopNote),
) -> Result<(Vec<Vec<u8>>, LoopFit), EncodeErr> {
    check_channel(input, sound, channel)?;
    let resolved = resolve_input(input, sound, Some(spec), LoopOrigin::Cli, None, true, note)?;
    let source = resolved.loop_range.ok_or_else(|| EncodeErr::Format("exact loop needs a loop".into()))?;
    let channels = usize::from(sound.channels);
    let fit = fit_loop(source, (sound.samples.len() / channels) as u64, resolved.sample_rate)?;
    check_rate(input, fit.rate, sound.channels)?;
    let adjusted;
    let samples = if fit.target == source {
        &sound.samples
    } else {
        adjusted = sound_edit::resample_loop(&sound.samples, channels, source.0 as usize..source.1 as usize,
            fit.target.0 as usize..fit.target.1 as usize)
            .ok_or_else(|| EncodeErr::Format("cannot fit the loop into the output sound".into()))?;
        &adjusted
    };
    let settings = Resolved { sample_rate: fit.rate, loop_range: Some(fit.target) };
    Ok((encode_resolved(samples, sound.channels, settings, name, channel)?, fit))
}
