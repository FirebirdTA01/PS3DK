//! The sound input of a new PAMF: raw LPCM as `pamftool` takes it, or a WAV file
//! that is turned into it.

use std::ops::Range;

use pamftool::LPCM_UNIT;

use crate::inspect::{known, Fact};

/// Bytes of one frame: a left and a right sample of 16 bits.
const FRAME: usize = 4;
/// The subformat of an extensible WAV header that says PCM.
const PCM_GUID: [u8; 16] = [1, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71];

/// A sound that is ready for a PAMF: 48 kHz, 16 bit, stereo, big-endian.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Sound {
    pub lpcm: Vec<u8>,
    /// Whether it was converted from a WAV file.
    pub from_wav: bool,
}

impl Sound {
    /// Take the contents of a file.  A WAV file is known by its header; anything
    /// else is raw LPCM, unless its name says that it should be a WAV file.
    pub fn read(data: Vec<u8>, named_wav: bool) -> Result<Sound, String> {
        let from_wav = data.len() >= 12 && data[..4] == *b"RIFF" && data[8..12] == *b"WAVE";
        if named_wav && !from_wav {
            return Err("the file is named .wav but has no RIFF/WAVE header".into());
        }
        let lpcm = if from_wav { lpcm_from_wav(data)? } else { data };
        check_length(lpcm.len())?;
        Ok(Sound { lpcm, from_wav })
    }

    /// Frames, which are samples per channel.
    pub fn frames(&self) -> usize {
        self.lpcm.len() / FRAME
    }

    pub fn facts(&self) -> Vec<Fact> {
        let source = if self.from_wav { "WAV file, converted to raw LPCM" } else { "raw LPCM, taken as it is" };
        vec![
            known("Samples per channel", self.frames().to_string()),
            known("Length", format!("{:.3} s", self.frames() as f64 / 48_000.0)),
            known("Source", source.into()),
        ]
    }
}

/// The sound must be whole units of 5 ms.  Nothing is added or cut here; the text
/// says how much is missing.
fn check_length(len: usize) -> Result<(), String> {
    if len == 0 {
        return Err("the sound is empty".into());
    }
    if len % FRAME != 0 {
        return Err(format!("the sound has {len} bytes, not whole stereo frames of {FRAME} bytes; is it 16 bit stereo?"));
    }
    let (frames, unit) = (len / FRAME, LPCM_UNIT / FRAME);
    match frames % unit {
        0 => Ok(()),
        over => Err(format!(
            "the sound has {frames} samples per channel, not a multiple of {unit} (5 ms); add {} samples of silence per channel or cut {over}",
            unit - over
        )),
    }
}

fn u16_at(b: &[u8], at: usize) -> u16 {
    u16::from_le_bytes([b[at], b[at + 1]])
}

fn u32_at(b: &[u8], at: usize) -> u32 {
    u32::from_le_bytes([b[at], b[at + 1], b[at + 2], b[at + 3]])
}

/// The samples of a WAV file of 48 kHz, 16 bit PCM, stereo, in big-endian order.
/// `data` starts with a RIFF/WAVE header.  They are turned in their place, because a
/// long sound may not fit into the memory twice.
fn lpcm_from_wav(mut data: Vec<u8>) -> Result<Vec<u8>, String> {
    let samples = wav_samples(&data)?;
    data.truncate(samples.end);
    data.drain(..samples.start);
    data.chunks_exact_mut(2).for_each(|sample| sample.swap(0, 1));
    Ok(data)
}

/// Where the samples are.
fn wav_samples(data: &[u8]) -> Result<Range<usize>, String> {
    let mut rest = &data[12..];
    let mut has_format = false;
    while rest.len() >= 8 {
        let (id, size) = (&rest[..4], u32_at(rest, 4) as usize);
        let Some(body) = rest[8..].get(..size) else {
            return Err(format!("the WAV file is cut short: its {:?} part says {size} bytes, {} are there", String::from_utf8_lossy(id), rest.len() - 8));
        };
        match id {
            b"fmt " if has_format => return Err("the WAV file has two format descriptions".into()),
            b"fmt " => {
                check_format(body)?;
                has_format = true;
            }
            b"data" if !has_format => return Err("the WAV file has no format description before its samples".into()),
            b"data" => {
                let start = data.len() - rest.len() + 8;
                return Ok(start..start + body.len());
            }
            _ => {}
        }
        // A part of odd size is followed by one byte of padding.
        rest = rest.get(8 + size + size % 2..).unwrap_or(&[]);
    }
    Err("the WAV file has no samples".into())
}

fn check_format(f: &[u8]) -> Result<(), String> {
    if f.len() < 16 {
        return Err("the format description of the WAV file is cut short".into());
    }
    let (tag, channels, rate, align, bits) = (u16_at(f, 0), u16_at(f, 2), u32_at(f, 4), u16_at(f, 12), u16_at(f, 14));
    match tag {
        1 => {}
        0xFFFE => {
            if f.len() < 40 || u16_at(f, 16) < 22 {
                return Err("the extended format description of the WAV file is cut short".into());
            }
            if f[24..40] != PCM_GUID {
                return Err("the WAV file is not PCM (its extended header names another format); convert it to 16 bit PCM".into());
            }
            let valid = u16_at(f, 18);
            if valid != 16 {
                return Err(format!("the WAV file has {valid} valid bits per sample; a PAMF needs 16"));
            }
            let speakers = u32_at(f, 20);
            // 0 leaves the speakers open; 3 is front left and front right.
            if speakers != 0 && speakers != 3 {
                return Err(format!("the WAV file names other speakers than left and right (mask {speakers:#x})"));
            }
        }
        _ => return Err(format!("the WAV file is not PCM (format {tag:#x}); convert it to 16 bit PCM")),
    }
    if channels != 2 {
        return Err(format!("the WAV file has {channels} channels; a PAMF needs 2"));
    }
    if rate != 48_000 {
        return Err(format!("the WAV file has {rate} Hz; a PAMF needs 48000 Hz"));
    }
    if bits != 16 {
        return Err(format!("the WAV file has {bits} bits per sample; a PAMF needs 16"));
    }
    if usize::from(align) != FRAME {
        return Err(format!("the WAV file says {align} bytes per frame; 16 bit stereo has {FRAME}"));
    }
    Ok(())
}
