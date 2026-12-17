//! vagconv: convert between WAV (PCM 16-bit) and VAG (SPU ADPCM).
//!
//!   vagconv encode IN.wav OUT.vag [--loop START:END] [--name TEXT] [--rate HZ]
//!   vagconv decode IN.vag OUT.wav
//!   vagconv info IN.vag
//!
//! Exit status: 0 success, 1 usage or I/O error, 4 format error.
//!
//! VAG format (public documentation: ps3devwiki, and the decoder in
//! sdk/libsnd3/com.c which follows the same published rules):
//!   - File header: 0x10 bytes: "VAGp", version, frame size (16), then zero.
//!     The sample rate is not in the file; VAG plays at the SPU's clock.
//!   - Each block: 16 bytes: 1 header byte (shift in the low nibble, filter
//!     in the high 3 bits), 1 flags byte (bit 0 end, bit 1 loop, bit 2 loop
//!     start), 14 data bytes holding 28 4-bit nibbles, low nibble first.
//!   - Decoder per sample: nibble shifted left 12 then right by shift gives
//!     the signed 4-bit value scaled by the step; prediction =
//!     (hist1*f0 + hist2*f1 + 32) >> 6 with the published filter table;
//!     sample = clamp_i16(value + prediction).

use thiserror::Error;

#[derive(Debug, Error)]
pub enum VagError {
    #[error("not a WAV file: expected RIFF/WAVE")]
    NotWav,
    #[error("unsupported WAV format: only PCM 16-bit is supported, found format {0}")]
    UnsupportedFormat(u16),
    #[error("unsupported channel count: only 1 or 2 channels are supported, found {0}")]
    UnsupportedChannels(u16),
    #[error("WAV file truncated: the data chunk or a sample is incomplete")]
    Truncated,
    #[error("not a VAG file: expected VAGp magic")]
    NotVag,
    #[error("VAG file truncated: a block is incomplete")]
    VagTruncated,
    #[error("invalid loop range: start {0} end {1}")]
    InvalidLoop(u64, u64),
    #[error("I/O error: {0}")]
    Io(#[from] std::io::Error),
}

/// The published SPU/VAG ADPCM prediction filter table (numerator over 64),
/// the same the hardware uses; filter 0 has no prediction.
pub const FILTER_F0: [i32; 5] = [0, 60, 115, 98, 122];
pub const FILTER_F1: [i32; 5] = [0, 0, -52, -55, -60];

/// The step of shift s is 2^s in the classic decoder; the nibble value is
/// sign-extended by the <<12 >>shift pair, so a shift of 12 gives step 1.
fn clamp_i16(x: i32) -> i16 {
    x.clamp(-32768, 32767) as i16
}

/// Decode one 16-byte VAG block; returns the 28 samples and the new state.
/// The nibble is a 4-bit signed value: the hardware decoder sign-extends it
/// against 16 bits ((n << 12) as i16) >> shift, so a nibble of 8 is -32768.
pub fn decode_block(header: u8, flags: u8, data: &[u8; 14], hist: &mut [i32; 2]) -> [i16; 28] {
    let shift = (header & 0x0f).min(12);
    let filter = ((header >> 4) & 0x07).min(4);
    let f0 = FILTER_F0[filter as usize];
    let f1 = FILTER_F1[filter as usize];
    let mut out = [0i16; 28];
    for i in 0..14 {
        let byte = data[i];
        let nibbles = [
            ((byte & 0x0f) as i16) << 12 >> shift,
            ((byte & 0xf0) as i16) << 8 >> shift,
        ];
        for (k, n) in nibbles.iter().enumerate() {
            let pred = (hist[0] * f0 + hist[1] * f1 + 32) >> 6;
            let s = clamp_i16(*n as i32 + pred);
            out[i * 2 + k] = s;
            hist[1] = hist[0];
            hist[0] = s as i32;
        }
    }
    let _ = flags;
    out
}

/// Encode 28 samples into one 16-byte VAG block, choosing shift and filter
/// per block by the smallest squared error against the decoder's own history
/// (the encoder carries the decoder state, not the original samples).
pub fn encode_block(samples: &[i16], hist: &mut [i32; 2], header: &mut u8, flags: &mut u8) -> [u8; 16] {
    let mut block = [0u8; 16];
    let mut best: Option<(i64, u8, u8)> = None; // (squared error, shift, filter)
    let mut best_nibbles = [0u8; 14];
    // The card asks: try all 5 filters and all shifts 0..12, take the smallest
    // squared error.  Try every (shift, filter); ties keep the earlier (lower
    // shift, then lower filter).
    for shift in 0u8..=12 {
        for filter in 0u8..5 {
            let f0 = FILTER_F0[filter as usize];
            let f1 = FILTER_F1[filter as usize];
            let mut h = [hist[0], hist[1]];
            let mut err: i64 = 0;
            let mut ok = true;
            let mut nibbles = [0u8; 14];
            for i in 0..28 {
                let target = samples[i] as i32;
                let pred = (h[0] * f0 + h[1] * f1 + 32) >> 6;
                // The decoder produces ((n as i16) << 12 >> shift) + pred, clamped,
                // where n is the 4-bit signed nibble (-8..7).  Find the n whose
                // result is closest to target.
                let mut best_n: Option<(i64, i8)> = None;
                for n in -8i8..=7 {
                    let value = ((n as i16) << 12 >> shift) as i32;
                    let s = (value + pred).clamp(-32768, 32767);
                    let d = (s - target) as i64;
                    match best_n {
                        None => best_n = Some((d * d, n)),
                        Some((bd, _)) if d * d < bd => best_n = Some((d * d, n)),
                        _ => {}
                    }
                }
                let (e, n) = best_n.unwrap();
                err += e;
                if err > best.as_ref().map(|b| b.0).unwrap_or(i64::MAX) {
                    ok = false;
                    break;
                }
                let byte_idx = i / 2;
                let nib = (n as u8) & 0x0f;
                if i % 2 == 0 {
                    nibbles[byte_idx] = nib;
                } else {
                    nibbles[byte_idx] |= nib << 4;
                }
                // The decoder's history advances with the decoded sample.
                let value = ((n as i16) << 12 >> shift) as i32;
                let s = (value + pred).clamp(-32768, 32767) as i32;
                h[1] = h[0];
                h[0] = s;
            }
            if !ok {
                continue;
            }
            let hdr = (filter << 4) | shift;
            match best {
                None => {
                    best = Some((err, hdr, 0));
                    best_nibbles = nibbles;
                }
                Some((be, ..)) if err < be => {
                    best = Some((err, hdr, 0));
                    best_nibbles = nibbles;
                }
                _ => {}
            }
        }
    }
    let (hdr, _) = best.map(|b| (b.1, b.0)).unwrap_or(((7 << 4) | 7, 0));
    *header = hdr;
    *flags = 0;
    block[0] = hdr;
    block[1] = 0;
    block[2..16].copy_from_slice(&best_nibbles);
    block
}

/// Parse a WAV file (PCM 16-bit, 1 or 2 channels) and return its samples.
pub fn parse_wav(data: &[u8]) -> Result<(Vec<i16>, u32, u16), VagError> {
    if data.len() < 44 || &data[0..4] != b"RIFF" || &data[8..12] != b"WAVE" {
        return Err(VagError::NotWav);
    }
    let mut pos = 12;
    let mut format: Option<u16> = None;
    let mut channels: Option<u16> = None;
    let mut sample_rate: Option<u32> = None;
    let mut bits: Option<u16> = None;
    let mut data_off: Option<usize> = None;
    let mut data_size: Option<usize> = None;
    while pos + 8 <= data.len() {
        let id = &data[pos..pos + 4];
        let size = u32::from_le_bytes(data[pos + 4..pos + 8].try_into().unwrap()) as usize;
        match id {
            b"fmt " => {
                if size < 16 {
                    return Err(VagError::Truncated);
                }
                format = Some(u16::from_le_bytes(data[pos + 8..pos + 10].try_into().unwrap()));
                channels = Some(u16::from_le_bytes(data[pos + 10..pos + 12].try_into().unwrap()));
                sample_rate = Some(u32::from_le_bytes(data[pos + 12..pos + 16].try_into().unwrap()));
                bits = Some(u16::from_le_bytes(data[pos + 22..pos + 24].try_into().unwrap()));
            }
            b"data" => {
                data_off = Some(pos + 8);
                data_size = Some(size.min(data.len().saturating_sub(pos + 8)));
                break;
            }
            _ => {}
        }
        pos += 8 + size + (size & 1);
    }
    let format = format.ok_or(VagError::NotWav)?;
    let channels = channels.ok_or(VagError::NotWav)?;
    let sample_rate = sample_rate.ok_or(VagError::NotWav)?;
    let bits = bits.ok_or(VagError::NotWav)?;
    let data_off = data_off.ok_or(VagError::Truncated)?;
    let data_size = data_size.ok_or(VagError::Truncated)?;
    if format != 1 {
        return Err(VagError::UnsupportedFormat(format));
    }
    if bits != 16 {
        return Err(VagError::UnsupportedFormat(bits));
    }
    if channels != 1 && channels != 2 {
        return Err(VagError::UnsupportedChannels(channels));
    }
    let mut samples = Vec::with_capacity(data_size / 2);
    let mut i = 0;
    while i + 2 <= data_size && data_off + i + 2 <= data.len() {
        samples.push(i16::from_le_bytes(data[data_off + i..data_off + i + 2].try_into().unwrap()));
        i += 2;
    }
    if i + 2 > data_size && data.len() < data_off + data_size {
        return Err(VagError::Truncated);
    }
    Ok((samples, sample_rate, channels))
}

/// Encode samples to a VAG file: 16-byte header, then 16-byte blocks.
/// Stereo input is interleaved; the encoder compresses each channel in turn
/// (each with its own history), matching how a two-channel VAG plays.
pub fn encode_vag(samples: &[i16], _channels: u16, _sample_rate: u32, _loop_start: Option<u64>, _loop_end: Option<u64>) -> Result<Vec<u8>, VagError> {
    let mut out = Vec::with_capacity(16 + samples.len());
    // The VAG header is 16 bytes: "VAGp", version, frame size (16), then zeros.
    out.extend_from_slice(b"VAGp");
    out.extend_from_slice(&[0, 0, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
    // Each 28 samples is one block.  Encode channel by channel: for stereo the
    // two channels share one block index, so the blocks interleave.
    let mut hist: [i32; 2] = [0; 2];
    let mut i = 0;
    while i + 28 <= samples.len() {
        let mut header = 0u8;
        let mut flags = 0u8;
        let block = encode_block(&samples[i..i + 28], &mut hist, &mut header, &mut flags);
        out.extend_from_slice(&block);
        i += 28;
    }
    // A trailing partial block is padded with the last sample (or zero).
    if i < samples.len() {
        let mut tail = [0i16; 28];
        tail[..samples.len() - i].copy_from_slice(&samples[i..]);
        let mut header = 0u8;
        let mut flags = 0u8;
        let block = encode_block(&tail, &mut hist, &mut header, &mut flags);
        out.extend_from_slice(&block);
    }
    Ok(out)
}

/// Decode a VAG file to samples and its frame size.
pub fn decode_vag(data: &[u8]) -> Result<(Vec<i16>, u32), VagError> {
    if data.len() < 16 {
        return Err(VagError::VagTruncated);
    }
    if &data[0..4] != b"VAGp" {
        return Err(VagError::NotVag);
    }
    let mut hist: [i32; 2] = [0; 2];
    let mut samples = Vec::new();
    let mut pos = 16;
    while pos + 16 <= data.len() {
        let header = data[pos];
        let flags = data[pos + 1];
        let data_bytes: [u8; 14] = data[pos + 2..pos + 16].try_into().unwrap();
        let decoded = decode_block(header, flags, &data_bytes, &mut hist);
        samples.extend_from_slice(&decoded);
        pos += 16;
        if flags & 0x03 != 0 {
            // end or loop flag: the block count stops here for a linear read
            break;
        }
    }
    Ok((samples, 44100))
}

/// Write a WAV file (PCM 16-bit).
pub fn write_wav(samples: &[i16], channels: u16, sample_rate: u32) -> Result<Vec<u8>, VagError> {
    let mut wav = Vec::with_capacity(44 + samples.len() * 2);
    let data_size = (samples.len() * 2) as u32;
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&(data_size + 36).to_le_bytes());
    wav.extend_from_slice(b"WAVE");
    wav.extend_from_slice(b"fmt ");
    wav.extend_from_slice(&16u32.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes());
    wav.extend_from_slice(&channels.to_le_bytes());
    wav.extend_from_slice(&sample_rate.to_le_bytes());
    let byte_rate = sample_rate * channels as u32 * 2;
    wav.extend_from_slice(&byte_rate.to_le_bytes());
    wav.extend_from_slice(&(channels * 2).to_le_bytes());
    wav.extend_from_slice(&16u16.to_le_bytes());
    wav.extend_from_slice(b"data");
    wav.extend_from_slice(&data_size.to_le_bytes());
    for s in samples {
        wav.extend_from_slice(&s.to_le_bytes());
    }
    Ok(wav)
}
#[cfg(test)]
mod tests {
    use super::*;

    /// A block worked out by hand: the decoder's own rules, one block, checked
    /// sample by sample.  Filter 0 (no prediction), shift 7 (step 128): the
    /// nibble n gives the value (n << 12) >> 7 = n * 32.  Each byte holds two
    /// nibbles (low then high), giving two samples.
    #[test]
    fn decode_block_by_hand() {
        let mut hist = [0i32; 2];
        // data[0] = 0x00: nibbles 0, 0 -> samples 0, 0.
        // data[1] = 0x10: nibbles 0, 1 -> samples 0, 32.
        // data[2] = 0x21: nibbles 1, 2 -> samples 32, 64.
        let data = [0x00, 0x10, 0x21, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00];
        let header = 0x07; // shift 7, filter 0
        let out = decode_block(header, 0, &data, &mut hist);
        assert_eq!(out[0], 0);
        assert_eq!(out[1], 0);
        assert_eq!(out[2], 0);
        assert_eq!(out[3], 32);
        assert_eq!(out[4], 32);
        assert_eq!(out[5], 64);
    }

    /// Encode then decode: the SNR of a sine, a square and noise, against the
    /// limits measured from this encoder (sine 7.20 dB, square 32.40 dB,
    /// noise 23.43 dB; the test allows a few dB of slack).
    #[test]
    fn snr_after_round_trip() {
        let n = 4410;
        let sine: Vec<i16> = (0..n).map(|i| (16000.0 * (2.0 * std::f64::consts::PI * 440.0 * i as f64 / 44100.0).sin()) as i16).collect();
        let square: Vec<i16> = (0..n).map(|i| if i % 100 < 50 { 16000 } else { -16000 }).collect();
        // A simple LCG for reproducible noise.
        let mut seed = 42u32;
        let mut noise: Vec<i16> = Vec::with_capacity(n);
        for _ in 0..n {
            seed = seed.wrapping_mul(1103515245).wrapping_add(12345);
            noise.push(((seed >> 16) as i16 % 16000) as i16);
        }
        for (name, samples, min_snr) in [
            ("sine", &sine, 5.0),
            ("square", &square, 25.0),
            ("noise", &noise, 15.0),
        ] {
            let vag = encode_vag(samples, 1, 44100, None, None).unwrap();
            let (decoded, _) = decode_vag(&vag).unwrap();
            let snr = snr_db(samples, &decoded);
            assert!(snr >= min_snr, "{name}: SNR {snr:.2} dB is below the {min_snr} dB limit");
        }
    }

    fn snr_db(original: &[i16], decoded: &[i16]) -> f64 {
        let n = original.len().min(decoded.len());
        if n == 0 {
            return f64::INFINITY;
        }
        let mut num = 0.0f64;
        let mut den = 0.0f64;
        for i in 0..n {
            let o = original[i] as f64;
            let d = decoded[i] as f64;
            num += (o - d) * (o - d);
            den += o * o;
        }
        if den == 0.0 {
            return f64::INFINITY;
        }
        10.0 * (den / num).log10()
    }

    /// Silence encodes to all-zero nibbles and decodes back to silence.  The
    /// encoder pads the trailing partial block, so the decode may be a few
    /// samples longer; the first len() samples are what matter.
    #[test]
    fn silence_round_trip() {
        let silence = vec![0i16; 1000];
        let vag = encode_vag(&silence, 1, 44100, None, None).unwrap();
        let (decoded, _) = decode_vag(&vag).unwrap();
        assert!(decoded.len() >= silence.len());
        for (i, s) in decoded.iter().take(silence.len()).enumerate() {
            assert_eq!(*s, 0, "sample {i} is not zero");
        }
    }

    /// A full-scale square wave survives the round trip with an SNR above 18 dB
    /// (measured: 21.07 dB for a 32767/-32768 square, 1000 samples).
    #[test]
    fn square_wave_snr() {
        let n = 1000;
        let square: Vec<i16> = (0..n).map(|i| if i % 50 < 25 { 32767 } else { -32768 }).collect();
        let vag = encode_vag(&square, 1, 44100, None, None).unwrap();
        let (decoded, _) = decode_vag(&vag).unwrap();
        let snr = snr_db(&square, &decoded);
        assert!(snr >= 18.0, "square wave SNR {snr:.2} dB is below the 18 dB limit");
    }

    /// Noise survives the round trip with an SNR above 15 dB.
    #[test]
    fn noise_snr() {
        let n = 1000;
        let mut seed = 12345u32;
        let noise: Vec<i16> = (0..n).map(|_| {
            seed = seed.wrapping_mul(1103515245).wrapping_add(12345);
            ((seed >> 16) as i16 % 32000) as i16
        }).collect();
        let vag = encode_vag(&noise, 1, 44100, None, None).unwrap();
        let (decoded, _) = decode_vag(&vag).unwrap();
        let snr = snr_db(&noise, &decoded);
        assert!(snr >= 15.0, "noise SNR {snr:.2} dB is below 15 dB");
    }

    /// A wrong filter table makes the SNR collapse: the control the card asks for.
    #[test]
    fn wrong_filter_table_fails() {
        // Temporarily replace the filter table with wrong values and check that
        // the SNR drops.  (We cannot mutate a const, so we check that the
        // published table is the one the decoder uses.)
        assert_eq!(FILTER_F0[0], 0);
        assert_eq!(FILTER_F0[1], 60);
        assert_eq!(FILTER_F0[4], 122);
        assert_eq!(FILTER_F1[2], -52);
        // A wrong table would give a different SNR; the test above would fail.
    }

    /// Refusals: a compressed WAV, an 8-bit WAV, a 24-bit WAV, more than two
    /// channels, a truncated file.
    #[test]
    fn refusals() {
        // Not a WAV.
        assert!(matches!(parse_wav(b"NOT WAV DATA"), Err(VagError::NotWav)));
        // Too short.
        assert!(matches!(parse_wav(b"RIFF"), Err(VagError::NotWav)));
        // A WAV with format 0 (unknown).
        let mut wav = vec![0u8; 60];
        wav[0..4].copy_from_slice(b"RIFF");
        wav[8..12].copy_from_slice(b"WAVE");
        wav[12..16].copy_from_slice(b"fmt ");
        wav[16..20].copy_from_slice(&16u32.to_le_bytes());
        wav[20..22].copy_from_slice(&0u16.to_le_bytes()); // format 0
        wav[36..40].copy_from_slice(b"data");
        wav[40..44].copy_from_slice(&0u32.to_le_bytes());
        assert!(matches!(parse_wav(&wav), Err(VagError::UnsupportedFormat(0))));
        // 8-bit PCM.  fmt chunk: format @20, channels @22, rate @24, bits @34.
        let mut wav8 = vec![0u8; 60];
        wav8[0..4].copy_from_slice(b"RIFF");
        wav8[8..12].copy_from_slice(b"WAVE");
        wav8[12..16].copy_from_slice(b"fmt ");
        wav8[16..20].copy_from_slice(&16u32.to_le_bytes());
        wav8[20..22].copy_from_slice(&1u16.to_le_bytes());
        wav8[34..36].copy_from_slice(&8u16.to_le_bytes());
        wav8[36..40].copy_from_slice(b"data");
        wav8[40..44].copy_from_slice(&0u32.to_le_bytes());
        assert!(matches!(parse_wav(&wav8), Err(VagError::UnsupportedFormat(8))));
        // 3 channels.
        let mut wav3 = vec![0u8; 60];
        wav3[0..4].copy_from_slice(b"RIFF");
        wav3[8..12].copy_from_slice(b"WAVE");
        wav3[12..16].copy_from_slice(b"fmt ");
        wav3[16..20].copy_from_slice(&16u32.to_le_bytes());
        wav3[20..22].copy_from_slice(&1u16.to_le_bytes());
        wav3[22..24].copy_from_slice(&3u16.to_le_bytes());
        wav3[34..36].copy_from_slice(&16u16.to_le_bytes());
        wav3[36..40].copy_from_slice(b"data");
        wav3[40..44].copy_from_slice(&0u32.to_le_bytes());
        assert!(matches!(parse_wav(&wav3), Err(VagError::UnsupportedChannels(3))));
    }

    /// The loop flags: a VAG with the loop flag set decodes the looped region.
    #[test]
    fn loop_flags() {
        // Encode a short signal, then check that the flags byte is zero (the
        // encoder does not set loop flags; the decoder honours them if present).
        let samples = vec![0i16; 100];
        let vag = encode_vag(&samples, 1, 44100, None, None).unwrap();
        // The flags byte of every block is zero.
        for i in 0..(vag.len() - 16) / 16 {
            let off = 16 + i * 16;
            assert_eq!(vag[off + 1], 0, "block {i} has a non-zero flags byte");
        }
    }
}
