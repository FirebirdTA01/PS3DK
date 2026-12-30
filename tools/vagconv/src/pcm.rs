//! PCM sound file readers for RIFF WAVE (with `smpl` loops) and Apple AIFF 1.3 /
//! AIFF-C (with `INST` + `MARK` loops).
//!
//! One chunk reader for RIFF (little-endian sizes) and one for IFF (big-endian
//! sizes).  Every size read from a header is checked against the slice length
//! before any allocation or indexing.

use crate::{PcmSound, SoundFormat, StoredLoop, VagError, VAG_SAMPLES_PER_BLOCK};

const BLOCK: u64 = VAG_SAMPLES_PER_BLOCK as u64;

/// Nearest 1 or 2 valid complete loop ranges `(start, end)` in samples for a
/// sound of `frames` samples per channel.  Works in block numbers (multiples of
/// 28) with checked arithmetic so every returned range satisfies
/// `s % 28 == 0 && e % 28 == 0 && s < e && e <= frames`, even at `u64::MAX`.
/// Returns empty only when `frames < 28`.
pub fn nearest_loop_ranges(start: u64, end: u64, frames: u64) -> Vec<(u64, u64)> {
    let max_blocks = frames / BLOCK;
    if max_blocks == 0 {
        return Vec::new();
    }
    let last_start = max_blocks - 1;
    let s_down = (start / BLOCK).min(last_start);
    let s_up = (start / BLOCK).saturating_add(1).min(last_start);
    let e_down = (end / BLOCK).clamp(1, max_blocks);
    let e_up = (end / BLOCK).saturating_add(1).clamp(1, max_blocks);

    let start_cands = [
        s_down,
        s_up,
        e_down.saturating_sub(1).min(last_start),
        e_up.saturating_sub(1).min(last_start),
    ];
    let end_cands = [
        e_down,
        e_up,
        s_down.saturating_add(1).min(max_blocks),
        s_up.saturating_add(1).min(max_blocks),
    ];

    let mut pairs: Vec<(u64, u64)> = Vec::new();
    for &sb in &start_cands {
        for &eb in &end_cands {
            if sb < eb && eb <= max_blocks {
                if let (Some(s), Some(e)) = (sb.checked_mul(BLOCK), eb.checked_mul(BLOCK)) {
                    if !pairs.contains(&(s, e)) {
                        pairs.push((s, e));
                    }
                }
            }
        }
    }
    pairs.sort_by_key(|&(s, e)| {
        let ds = s.abs_diff(start);
        let de = e.abs_diff(end);
        (u128::from(ds) + u128::from(de), ds.max(de), s, e)
    });
    pairs.truncate(2);
    pairs
}

/// Parse a WAV, AIFF or AIFF-C file, detecting the container from its magic bytes.
pub fn parse_sound(data: &[u8]) -> Result<PcmSound, VagError> {
    if data.len() >= 12 {
        if &data[0..4] == b"RIFF" && &data[8..12] == b"WAVE" {
            return parse_wav_sound(data);
        }
        if &data[0..4] == b"FORM" && (&data[8..12] == b"AIFF" || &data[8..12] == b"AIFC") {
            return parse_aiff(data);
        }
    }
    Err(VagError::NotSound)
}

/// Parse a WAV file (PCM 16-bit, 1 or 2 channels) and any `smpl` loop chunk.
///
/// Uses one RIFF chunk reader.  A damaged or truncated `smpl` chunk becomes
/// `StoredLoop::Unsupported` and never breaks a WAV whose `fmt ` and `data`
/// chunks are valid.
pub fn parse_wav_sound(data: &[u8]) -> Result<PcmSound, VagError> {
    if data.len() < 12 || &data[0..4] != b"RIFF" || &data[8..12] != b"WAVE" {
        return Err(VagError::NotWav);
    }

    let riff_size = u32::from_le_bytes(data[4..8].try_into().unwrap()) as usize;
    // The declared RIFF boundary bounds smpl metadata (before and after data),
    // while PCM (fmt/data) stays readable up to data.len() even if RIFF size is wrong.
    let riff_end = 8usize
        .checked_add(riff_size)
        .map_or(data.len(), |end| end.min(data.len()));

    let mut pos = 12usize;
    let mut format: Option<u16> = None;
    let mut channels: Option<u16> = None;
    let mut sample_rate: Option<u32> = None;
    let mut bits: Option<u16> = None;
    let mut data_off: Option<usize> = None;
    let mut data_size: Option<usize> = None;
    let mut smpl_body: Option<&[u8]> = None;
    let mut smpl_err: Option<String> = None;

    while pos < data.len() {
        if data_off.is_some() {
            // After the first data chunk, only smpl inside the declared RIFF boundary
            // may have an effect; nothing behind data may return an error or alter fmt/data.
            if pos >= riff_end {
                break;
            }
            if pos + 4 <= riff_end && &data[pos..pos + 4] == b"smpl" {
                if pos + 8 > riff_end {
                    smpl_err = Some("truncated smpl chunk".into());
                    break;
                }
                let size = u32::from_le_bytes(data[pos + 4..pos + 8].try_into().unwrap()) as usize;
                let body_start = pos + 8;
                match body_start.checked_add(size).filter(|&e| e <= riff_end) {
                    Some(end) => {
                        if smpl_body.is_some() || smpl_err.is_some() {
                            smpl_err = Some("WAV has multiple smpl chunks; refusing to choose silently".into());
                        } else {
                            smpl_body = Some(&data[body_start..end]);
                        }
                        pos = match end.checked_add(size & 1) {
                            Some(next) if next <= riff_end => next,
                            _ => break,
                        };
                    }
                    None => {
                        smpl_err = Some("truncated smpl chunk".into());
                        break;
                    }
                }
            } else {
                if pos + 8 > riff_end {
                    break;
                }
                let size = u32::from_le_bytes(data[pos + 4..pos + 8].try_into().unwrap()) as usize;
                let body_start = pos + 8;
                let Some(end) = body_start.checked_add(size).filter(|&e| e <= riff_end) else {
                    break;
                };
                pos = match end.checked_add(size & 1) {
                    Some(next) if next <= riff_end => next,
                    _ => break,
                };
            }
            continue;
        }

        if pos + 8 > data.len() {
            break;
        }
        let id = &data[pos..pos + 4];
        let size = u32::from_le_bytes(data[pos + 4..pos + 8].try_into().unwrap()) as usize;
        let body_start = pos + 8;
        let body_end = body_start.checked_add(size);

        match id {
            b"fmt " => {
                if size < 16 {
                    return Err(VagError::Truncated);
                }
                let Some(end) = body_end.filter(|&e| e <= data.len()) else {
                    return Err(VagError::Truncated);
                };
                format = Some(u16::from_le_bytes(data[body_start..body_start + 2].try_into().unwrap()));
                channels = Some(u16::from_le_bytes(data[body_start + 2..body_start + 4].try_into().unwrap()));
                sample_rate = Some(u32::from_le_bytes(data[body_start + 4..body_start + 8].try_into().unwrap()));
                bits = Some(u16::from_le_bytes(data[body_start + 14..body_start + 16].try_into().unwrap()));
                pos = match end.checked_add(size & 1) {
                    Some(next) => next,
                    None => break,
                };
            }
            b"data" => {
                data_off = Some(body_start);
                data_size = Some(size);
                let Some(end) = body_end.filter(|&e| e <= data.len()) else {
                    // Checked below with WavDataTooLarge.
                    break;
                };
                pos = match end.checked_add(size & 1) {
                    Some(next) if next <= data.len() => next,
                    _ => break,
                };
            }
            b"smpl" => {
                // RIFF boundary applies to pre-data smpl too, without cutting off PCM:
                // an smpl tag counts only when all four tag bytes lie inside the RIFF.
                if pos + 4 <= riff_end {
                    if pos + 8 > riff_end || body_end.is_none_or(|e| e > riff_end) {
                        smpl_err = Some("truncated smpl chunk".into());
                    } else if smpl_body.is_some() || smpl_err.is_some() {
                        smpl_err = Some("WAV has multiple smpl chunks; refusing to choose silently".into());
                    } else {
                        smpl_body = Some(&data[body_start..body_end.unwrap()]);
                    }
                }
                let Some(end) = body_end.filter(|&e| e <= data.len()) else {
                    if pos + 4 > riff_end {
                        return Err(VagError::Truncated);
                    }
                    break;
                };
                pos = match end.checked_add(size & 1) {
                    Some(next) if next <= data.len() => next,
                    _ => break,
                };
            }
            _ => {
                let Some(end) = body_end.filter(|&e| e <= data.len()) else {
                    return Err(VagError::Truncated);
                };
                pos = match end.checked_add(size & 1) {
                    Some(next) if next <= data.len() => next,
                    _ => break,
                };
            }
        }
    }

    let format = format.ok_or(VagError::NotWav)?;
    let channels = channels.ok_or(VagError::NotWav)?;
    let sample_rate = sample_rate.ok_or(VagError::NotWav)?;
    let bits = bits.unwrap_or(16);
    let data_off = data_off.ok_or(VagError::Truncated)?;
    let data_size = data_size.ok_or(VagError::Truncated)?;
    if data_off.checked_add(data_size).is_none_or(|end| end > data.len()) {
        return Err(VagError::WavDataTooLarge(data_size as u64, data.len() as u64));
    }
    if format != 1 {
        return Err(VagError::UnsupportedFormat(format));
    }
    if bits != 16 {
        return Err(VagError::UnsupportedFormat(bits));
    }
    if channels != 1 && channels != 2 {
        return Err(VagError::UnsupportedChannels(channels));
    }
    let unit = 2u64 * u64::from(channels);
    if (data_size as u64) % unit != 0 {
        return Err(VagError::IncompleteData(data_size as u64, unit));
    }

    let mut samples = Vec::with_capacity(data_size / 2);
    for pair in data[data_off..data_off + data_size].chunks_exact(2) {
        samples.push(i16::from_le_bytes([pair[0], pair[1]]));
    }

    let frames = (data_size as u64) / unit;
    let stored_loop = if let Some(err) = smpl_err {
        Some(StoredLoop::Unsupported(err))
    } else if let Some(body) = smpl_body {
        parse_wav_smpl(body, frames)
    } else {
        None
    };

    Ok(PcmSound {
        format: SoundFormat::Wav,
        samples,
        sample_rate,
        channels,
        stored_loop,
    })
}

fn parse_wav_smpl(body: &[u8], frames: u64) -> Option<StoredLoop> {
    if body.len() < 36 {
        return Some(StoredLoop::Unsupported("truncated smpl chunk".into()));
    }
    let num_loops = u32::from_le_bytes(body[28..32].try_into().unwrap()) as u64;
    if num_loops == 0 {
        return None;
    }
    let needed = num_loops.checked_mul(24).and_then(|n| n.checked_add(36));
    if needed.is_none_or(|n| n > body.len() as u64) {
        return Some(StoredLoop::Unsupported("truncated smpl chunk".into()));
    }
    if num_loops > 1 {
        return Some(StoredLoop::Unsupported(format!(
            "WAV has {num_loops} smpl loops; refusing to choose one silently"
        )));
    }
    let entry = &body[36..60];
    let loop_type = u32::from_le_bytes(entry[4..8].try_into().unwrap());
    let start = u32::from_le_bytes(entry[8..12].try_into().unwrap()) as u64;
    let end_inclusive = u32::from_le_bytes(entry[12..16].try_into().unwrap()) as u64;
    let fraction = u32::from_le_bytes(entry[16..20].try_into().unwrap());
    let play_count = u32::from_le_bytes(entry[20..24].try_into().unwrap());

    match loop_type {
        0 => {}
        1 => return Some(StoredLoop::Unsupported("ping-pong loop (smpl type 1) is not supported by VAG".into())),
        2 => return Some(StoredLoop::Unsupported("backward loop (smpl type 2) is not supported by VAG".into())),
        other => return Some(StoredLoop::Unsupported(format!("unsupported smpl loop type {other}"))),
    }
    if fraction != 0 {
        return Some(StoredLoop::Unsupported(format!(
            "smpl loop has non-zero fraction {fraction}"
        )));
    }
    // RIFF smpl end is inclusive (the last sample that is played).
    let Some(end) = end_inclusive.checked_add(1) else {
        return Some(StoredLoop::Unsupported("smpl loop end overflows".into()));
    };
    if end <= start {
        return Some(StoredLoop::Unsupported(format!(
            "smpl loop end ({end}) is not after start ({start})"
        )));
    }
    if end > frames {
        return Some(StoredLoop::Unsupported(format!(
            "smpl loop {start}:{end} exceeds sound length ({frames} samples)"
        )));
    }
    Some(StoredLoop::Forward {
        start,
        end,
        limited_repeats: (play_count != 0).then_some(play_count),
    })
}

/// Parse an Apple AIFF 1.3 or AIFF-C file (PCM 16-bit, 1 or 2 channels) and any
/// `INST` + `MARK` loop metadata.
///
/// Uses one IFF chunk reader.  AIFF-C accepts only `NONE` (big-endian) and
/// `sowt` (little-endian) compression types.  A damaged `MARK` or `INST` chunk
/// becomes `StoredLoop::Unsupported` and never prevents decoding the audio.
pub fn parse_aiff(data: &[u8]) -> Result<PcmSound, VagError> {
    if data.len() < 12 || &data[0..4] != b"FORM" {
        return Err(VagError::NotAiff);
    }
    let format = match &data[8..12] {
        b"AIFF" => SoundFormat::Aiff,
        b"AIFC" => SoundFormat::AiffC,
        _ => return Err(VagError::NotAiff),
    };
    let form_size = u32::from_be_bytes(data[4..8].try_into().unwrap()) as usize;
    if form_size < 4 {
        return Err(VagError::AiffTruncated);
    }
    let Some(form_end) = 8usize.checked_add(form_size).filter(|&e| e <= data.len()) else {
        return Err(VagError::AiffTruncated);
    };

    let mut pos = 12usize;
    let mut comm: Option<(u16, u32, u16, u32, bool)> = None; // (ch, frames, bits, rate, little_endian)
    let mut ssnd: Option<&[u8]> = None;
    let mut mark_body: Option<&[u8]> = None;
    let mut inst_body: Option<&[u8]> = None;
    let mut loop_err: Option<String> = None;

    while pos < form_end {
        if pos + 8 > form_end {
            return Err(VagError::AiffTruncated);
        }
        let id = &data[pos..pos + 4];
        let size = u32::from_be_bytes(data[pos + 4..pos + 8].try_into().unwrap()) as usize;
        let body_start = pos + 8;
        let Some(body_end) = body_start.checked_add(size).filter(|&e| e <= form_end) else {
            if id == b"MARK" || id == b"INST" {
                let tag = std::str::from_utf8(id).unwrap_or("loop");
                loop_err = Some(format!("truncated {tag} chunk"));
                break;
            }
            return Err(VagError::AiffTruncated);
        };
        let body = &data[body_start..body_end];

        match id {
            b"COMM" => {
                if comm.is_some() {
                    return Err(VagError::DuplicateAiffChunk("COMM"));
                }
                let min_len = if format == SoundFormat::AiffC { 22 } else { 18 };
                if body.len() < min_len {
                    return Err(VagError::AiffTruncated);
                }
                let channels = u16::from_be_bytes(body[0..2].try_into().unwrap());
                let frames = u32::from_be_bytes(body[2..6].try_into().unwrap());
                let sample_size = u16::from_be_bytes(body[6..8].try_into().unwrap());
                let rate_ext: [u8; 10] = body[8..18].try_into().unwrap();
                let little_endian = if format == SoundFormat::AiffC {
                    match &body[18..22] {
                        b"NONE" => false,
                        b"sowt" => true,
                        other => return Err(VagError::UnsupportedCompression(format_fourcc(other))),
                    }
                } else {
                    false
                };
                if channels != 1 && channels != 2 {
                    return Err(VagError::UnsupportedChannels(channels));
                }
                if sample_size != 16 {
                    return Err(VagError::UnsupportedAiffSampleSize(sample_size));
                }
                let sample_rate = decode_ieee_extended_rate(&rate_ext)?;
                comm = Some((channels, frames, sample_size, sample_rate, little_endian));
            }
            b"SSND" => {
                if ssnd.is_some() {
                    return Err(VagError::DuplicateAiffChunk("SSND"));
                }
                ssnd = Some(body);
            }
            b"MARK" => {
                if mark_body.is_some() {
                    loop_err = Some("AIFF has multiple MARK chunks; refusing to choose silently".into());
                } else {
                    mark_body = Some(body);
                }
            }
            b"INST" => {
                if inst_body.is_some() {
                    loop_err = Some("AIFF has multiple INST chunks; refusing to choose silently".into());
                } else {
                    inst_body = Some(body);
                }
            }
            _ => {}
        }

        let pad = size & 1;
        if pad == 1 && body_end == form_end {
            break;
        }
        pos = match body_end.checked_add(pad) {
            Some(next) if next <= form_end => next,
            _ => return Err(VagError::AiffTruncated),
        };
    }

    let (channels, comm_frames, _bits, sample_rate, little_endian) = comm.ok_or(VagError::AiffTruncated)?;
    let expected_bytes = u64::from(comm_frames)
        .checked_mul(u64::from(channels))
        .and_then(|v| v.checked_mul(2))
        .ok_or(VagError::AiffTruncated)?;

    let samples = if comm_frames == 0 && ssnd.is_none() {
        Vec::new()
    } else {
        let body = ssnd.ok_or(VagError::AiffTruncated)?;
        if body.len() < 8 {
            return Err(VagError::AiffTruncated);
        }
        let offset = u32::from_be_bytes(body[0..4].try_into().unwrap()) as u64;
        let _block_size = u32::from_be_bytes(body[4..8].try_into().unwrap());
        let Some(audio_start) = 8u64.checked_add(offset).filter(|&s| s <= body.len() as u64) else {
            return Err(VagError::AiffTruncated);
        };
        let ssnd_bytes = (body.len() as u64) - audio_start;
        if ssnd_bytes != expected_bytes {
            return Err(VagError::AiffFrameMismatch {
                comm_frames,
                expected_bytes,
                ssnd_bytes,
            });
        }
        let audio = &body[audio_start as usize..];
        let mut out = Vec::with_capacity(audio.len() / 2);
        for pair in audio.chunks_exact(2) {
            let s = if little_endian {
                i16::from_le_bytes([pair[0], pair[1]])
            } else {
                i16::from_be_bytes([pair[0], pair[1]])
            };
            out.push(s);
        }
        out
    };

    let stored_loop = resolve_aiff_loop(inst_body, mark_body, loop_err, u64::from(comm_frames));

    Ok(PcmSound {
        format,
        samples,
        sample_rate,
        channels,
        stored_loop,
    })
}

fn format_fourcc(bytes: &[u8]) -> String {
    if bytes.iter().all(|b| b.is_ascii_graphic() || *b == b' ') {
        String::from_utf8_lossy(bytes).into_owned()
    } else {
        format!(
            "0x{:02x}{:02x}{:02x}{:02x}",
            bytes[0], bytes[1], bytes[2], bytes[3]
        )
    }
}

fn extended_to_f64(sign: bool, exp: u16, mant: u64) -> f64 {
    let shift = (exp as i32) - 16383 - 63;
    let v = (mant as f64) * 2.0f64.powi(shift);
    if sign { -v } else { v }
}

/// Decode an Apple AIFF 80-bit IEEE 754 extended float sample rate.
/// Refuses zero, negative, NaN, infinite, non-integer and out-of-u32 values,
/// naming the offending value in the error.
fn decode_ieee_extended_rate(bytes: &[u8; 10]) -> Result<u32, VagError> {
    let sign = (bytes[0] & 0x80) != 0;
    let exp = u16::from_be_bytes([bytes[0] & 0x7f, bytes[1]]);
    let mant = u64::from_be_bytes(bytes[2..10].try_into().unwrap());

    if exp == 0 && mant == 0 {
        return Err(VagError::InvalidAiffRate("0".into()));
    }
    if exp == 0x7fff {
        let label = if (mant & 0x7fff_ffff_ffff_ffff) != 0 {
            "NaN"
        } else if sign {
            "-inf"
        } else {
            "inf"
        };
        return Err(VagError::InvalidAiffRate(label.into()));
    }
    if sign {
        return Err(VagError::InvalidAiffRate(format!("{}", extended_to_f64(true, exp, mant))));
    }
    let unbiased = (exp as i32) - 16383;
    if !(0..=31).contains(&unbiased) {
        return Err(VagError::InvalidAiffRate(format!("{}", extended_to_f64(false, exp, mant))));
    }
    let shift = (63 - unbiased) as u32;
    let frac_mask = if shift == 64 { u64::MAX } else { (1u64 << shift) - 1 };
    if (mant & frac_mask) != 0 {
        return Err(VagError::InvalidAiffRate(format!("{}", extended_to_f64(false, exp, mant))));
    }
    let rate = mant >> shift;
    if rate == 0 || rate > u64::from(u32::MAX) {
        return Err(VagError::InvalidAiffRate(format!("{rate}")));
    }
    Ok(rate as u32)
}

fn parse_aiff_markers(body: &[u8]) -> Result<Vec<(i16, u64)>, String> {
    if body.len() < 2 {
        return Err("truncated MARK chunk".into());
    }
    let count = u16::from_be_bytes(body[0..2].try_into().unwrap()) as usize;
    let mut pos = 2usize;
    let mut markers = Vec::new();
    for _ in 0..count {
        if pos + 7 > body.len() {
            return Err("truncated MARK chunk".into());
        }
        let id = i16::from_be_bytes(body[pos..pos + 2].try_into().unwrap());
        let position = u32::from_be_bytes(body[pos + 2..pos + 6].try_into().unwrap()) as u64;
        let name_len = body[pos + 6] as usize;
        // AIFF Pascal string: 1 length byte + name bytes, padded to an even total byte count.
        let pstring_len = 1 + name_len + ((1 + name_len) & 1);
        let Some(next) = pos.checked_add(6).and_then(|p| p.checked_add(pstring_len)) else {
            return Err("truncated MARK chunk".into());
        };
        if next > body.len() {
            return Err("truncated MARK chunk".into());
        }
        markers.push((id, position));
        pos = next;
    }
    Ok(markers)
}

fn resolve_aiff_loop(
    inst_body: Option<&[u8]>,
    mark_body: Option<&[u8]>,
    loop_err: Option<String>,
    frames: u64,
) -> Option<StoredLoop> {
    if let Some(err) = loop_err {
        return Some(StoredLoop::Unsupported(err));
    }
    let parsed_markers = mark_body.map(parse_aiff_markers);

    let Some(inst) = inst_body else {
        // Damaged MARK chunk even without INST becomes Unsupported.
        if let Some(Err(e)) = parsed_markers {
            return Some(StoredLoop::Unsupported(e));
        }
        return None;
    };

    if inst.len() < 20 {
        return Some(StoredLoop::Unsupported("truncated INST chunk".into()));
    }
    let sustain_mode = i16::from_be_bytes(inst[8..10].try_into().unwrap());
    let sustain_begin = i16::from_be_bytes(inst[10..12].try_into().unwrap());
    let sustain_end = i16::from_be_bytes(inst[12..14].try_into().unwrap());
    let release_mode = i16::from_be_bytes(inst[14..16].try_into().unwrap());

    if sustain_mode == 0 && release_mode == 0 {
        if let Some(Err(e)) = parsed_markers {
            return Some(StoredLoop::Unsupported(e));
        }
        return None;
    }
    if sustain_mode != 0 && release_mode != 0 {
        return Some(StoredLoop::Unsupported(
            "AIFF has both a sustain loop and a release loop; refusing to choose silently".into(),
        ));
    }
    if sustain_mode == 0 && release_mode != 0 {
        return Some(StoredLoop::Unsupported(
            "AIFF has a release loop without a sustain loop; only sustain loops are supported".into(),
        ));
    }
    match sustain_mode {
        1 => {}
        2 => {
            return Some(StoredLoop::Unsupported(
                "AIFF sustain loop is ping-pong (forward/backward, mode 2), not supported by VAG".into(),
            ));
        }
        other => {
            return Some(StoredLoop::Unsupported(format!(
                "unsupported AIFF sustain loop play mode {other}"
            )));
        }
    }

    let markers = match parsed_markers {
        None => return Some(StoredLoop::Unsupported("AIFF INST sustain loop has no MARK chunk".into())),
        Some(Err(e)) => return Some(StoredLoop::Unsupported(e)),
        Some(Ok(m)) => m,
    };
    let mut begin_matches = markers.iter().filter(|&&(id, _)| id == sustain_begin);
    let Some(&(_, start)) = begin_matches.next() else {
        return Some(StoredLoop::Unsupported(format!(
            "AIFF INST sustain loop references missing begin marker {sustain_begin}"
        )));
    };
    if begin_matches.next().is_some() {
        return Some(StoredLoop::Unsupported(format!(
            "AIFF MARK chunk has duplicate marker ID {sustain_begin} used by sustain loop"
        )));
    }
    let mut end_matches = markers.iter().filter(|&&(id, _)| id == sustain_end);
    let Some(&(_, end)) = end_matches.next() else {
        return Some(StoredLoop::Unsupported(format!(
            "AIFF INST sustain loop references missing end marker {sustain_end}"
        )));
    };
    if end_matches.next().is_some() {
        return Some(StoredLoop::Unsupported(format!(
            "AIFF MARK chunk has duplicate marker ID {sustain_end} used by sustain loop"
        )));
    }

    // AIFF markers stand between sample frames, so `end` is already exclusive.
    if end <= start {
        return Some(StoredLoop::Unsupported(format!(
            "AIFF sustain loop end ({end}) is not after start ({start})"
        )));
    }
    if end > frames {
        return Some(StoredLoop::Unsupported(format!(
            "AIFF sustain loop {start}:{end} exceeds sound length ({frames} samples)"
        )));
    }
    Some(StoredLoop::Forward {
        start,
        end,
        limited_repeats: None,
    })
}
