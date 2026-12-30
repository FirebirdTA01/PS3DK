//! The opened sound, and the checks of what the user types.

use std::path::{Path, PathBuf};
use std::sync::Arc;

use vagconv::{decode_vag, encode_vag_channel, parse_sound, vag_info, PcmSound, SoundFormat, StoredLoop, VAG_SAMPLES_PER_BLOCK};

const BLOCK: u64 = VAG_SAMPLES_PER_BLOCK as u64;
/// The name field of the VAG header.
pub const MAX_NAME: usize = 16;

/// Source metadata survives a header override and edits to the working samples.
#[derive(Debug, Clone)]
pub(crate) struct PcmInfo {
    pub rate: u32,
    pub format: SoundFormat,
    pub stored_loop: Option<StoredLoop>,
}

/// A PCM or VAG file in memory.
#[derive(Debug, Clone)]
pub struct Sound {
    pub path: PathBuf,
    /// One or two channels of equal length.
    pub channels: Arc<Vec<Vec<i16>>>,
    pub rate: u32,
    /// Set for a VAG file.
    pub vag: Option<Vag>,
    pub(crate) pcm: Option<PcmInfo>,
}

#[derive(Debug, Clone)]
pub struct Vag {
    pub bytes: Vec<u8>,
    pub name: String,
    pub loop_range: Option<(u64, u64)>,
}

impl Sound {
    /// Open a file; its first bytes decide what it is, not its name.
    pub fn open(path: &Path) -> Result<Sound, String> {
        let bytes = std::fs::read(path).map_err(|e| format!("cannot read {}: {e}", path.display()))?;
        Sound::from_bytes(path, bytes).map_err(|e| format!("{}: {e}", path.display()))
    }

    pub fn from_bytes(path: &Path, bytes: Vec<u8>) -> Result<Sound, String> {
        let text = |e: vagconv::VagError| e.to_string();
        if bytes.starts_with(b"VAGp") {
            let info = vag_info(&bytes).map_err(text)?;
            let (samples, rate) = decode_vag(&bytes).map_err(text)?;
            let vag = Some(Vag { bytes, name: info.name, loop_range: info.loop_range });
            return Self::new(path, vec![samples], rate, vag, None);
        }
        if !bytes.starts_with(b"RIFF") && !bytes.starts_with(b"FORM") {
            return Err("neither a WAV, an AIFF nor a VAG file".into());
        }
        let sound = parse_sound(&bytes).map_err(text)?;
        Self::from_pcm(path, sound, None)
    }

    pub(crate) fn from_pcm(path: &Path, pcm: PcmSound, header_rate: Option<u32>) -> Result<Sound, String> {
        let info = PcmInfo { rate: pcm.sample_rate, format: pcm.format, stored_loop: pcm.stored_loop };
        let count = usize::from(pcm.channels);
        let channels = if count == 1 {
            vec![pcm.samples]
        } else {
            (0..count).map(|c| pcm.samples.iter().skip(c).step_by(count).copied().collect()).collect()
        };
        Self::new(path, channels, header_rate.unwrap_or(info.rate), None, Some(info))
    }

    fn new(path: &Path, channels: Vec<Vec<i16>>, rate: u32, vag: Option<Vag>, pcm: Option<PcmInfo>) -> Result<Self, String> {
        if channels[0].is_empty() {
            return Err("the file has no samples".into());
        }
        if rate == 0 {
            return Err("the sample rate is 0".into());
        }
        Ok(Sound { path: path.to_owned(), channels: Arc::new(channels), rate, vag, pcm })
    }

    /// Samples per channel.
    pub fn len(&self) -> usize {
        self.channels[0].len()
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum LoopField {
    Start,
    End,
}

/// Why a loop cannot be used, and valid values close to what was typed.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LoopError {
    pub field: LoopField,
    pub message: String,
    pub nearest: Vec<u64>,
}

/// The last sample at which a loop in a sound of `len` samples can end.
pub fn last_loop_end(len: usize) -> u64 {
    len as u64 / BLOCK * BLOCK
}

/// Check a loop as typed.  Nothing is rounded: a wrong value is an error that
/// names the valid ones beside it.
pub fn check_loop(start: &str, end: &str, len: usize) -> Result<(u64, u64), LoopError> {
    use LoopField::{End, Start};
    let last = last_loop_end(len);
    let error = |field, message: String, nearest| Err(LoopError { field, message, nearest });
    if last == 0 {
        return error(End, format!("the sound has {len} samples; a loop needs at least one block of {BLOCK}"), vec![]);
    }
    let read = |field, text: &str| {
        text.trim().parse::<u64>().map_err(|_| LoopError { field, message: "type a whole number of samples".into(), nearest: vec![] })
    };
    let beside = |value: u64, low: u64, high: u64| {
        let down = value / BLOCK * BLOCK;
        let mut near: Vec<u64> = [down, down.saturating_add(BLOCK)].into_iter().filter(|v| (low..=high).contains(v)).collect();
        if near.is_empty() {
            near.push(if value < low { low } else { high });
        }
        near
    };
    let start = read(Start, start)?;
    // With a good end, a start is offered only when it goes with that end.
    let typed_end = end.trim().parse::<u64>().ok().filter(|e| e % BLOCK == 0 && (BLOCK..=last).contains(e));
    let last_start = typed_end.unwrap_or(last) - BLOCK;
    if start % BLOCK != 0 {
        return error(Start, format!("{start} is not a multiple of {BLOCK} samples (one block)"), beside(start, 0, last_start));
    }
    if start >= last {
        return error(Start, format!("the loop must start before sample {last}"), vec![last_start]);
    }
    let end = read(End, end)?;
    if end % BLOCK != 0 {
        return error(End, format!("{end} is not a multiple of {BLOCK} samples (one block)"), beside(end, start + BLOCK, last));
    }
    if end > last {
        return error(End, format!("the sound has {len} samples; the last possible end is {last}"), vec![last]);
    }
    if end <= start {
        return error(End, "the loop must end after its start".into(), vec![start + BLOCK]);
    }
    Ok((start, end))
}

/// The header has 16 bytes for the name; a longer one is refused, not cut.
pub fn check_name(name: &str) -> Result<(), String> {
    if name.len() > MAX_NAME {
        return Err(format!("the name has {} bytes; the header holds {MAX_NAME}", name.len()));
    }
    if name.chars().any(char::is_control) {
        return Err("the name has a control character".into());
    }
    Ok(())
}

/// Encode every channel to a VAG file of its own.
pub fn encode(channels: &[Vec<i16>], rate: u32, name: &str, range: Option<(u64, u64)>) -> Result<Vec<Vec<u8>>, String> {
    check_name(name)?;
    std::thread::scope(|scope| {
        let jobs: Vec<_> = channels.iter().map(|c| scope.spawn(move || encode_vag_channel(c, rate, name, range))).collect();
        jobs.into_iter().map(|j| j.join().map_err(|_| "the encoder stopped".to_string())?.map_err(|e| e.to_string())).collect()
    })
}
