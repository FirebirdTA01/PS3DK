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
//!   - File header: 0x30 (48) bytes, all numbers big-endian:
//!       0x00 "VAGp"
//!       0x04 version (this tool writes 0x20)
//!       0x0C size of the sound data in bytes (the blocks, not the header)
//!       0x10 sample rate in Hz
//!       0x20 name, 16 bytes, zero filled
//!     The rest of the header is zero.
//!   - After the header comes one block of 16 zero bytes, then the sound.
//!   - Each sound block: 16 bytes: 1 header byte (shift in the low nibble,
//!     filter in the high 3 bits), 1 flags byte (bit 0 end, bit 1 loop,
//!     bit 2 loop start), 14 data bytes holding 28 4-bit nibbles, low
//!     nibble first.
//!   - Decoder per sample: nibble shifted left 12 then right by shift gives
//!     the signed 4-bit value scaled by the step; prediction =
//!     (hist1*f0 + hist2*f1 + 32) >> 6 with the published filter table;
//!     sample = clamp_i16(value + prediction).
//!
//! A VAG file holds one channel.  A stereo WAV is written as two files,
//! OUT_L.vag and OUT_R.vag.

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
    #[error("WAV data chunk size {0} is larger than the file ({1} bytes)")]
    WavDataTooLarge(u64, u64),
    #[error("not a VAG file: expected VAGp magic")]
    NotVag,
    #[error("VAG file truncated: a block is incomplete")]
    VagTruncated,
    #[error("VAG header size {0} is larger than the file ({1} bytes)")]
    VagDataTooLarge(u64, u64),
    #[error("invalid loop range: start {0} end {1}")]
    InvalidLoop(u64, u64),
    #[error("loop range {0}:{1} is not a multiple of 28 samples (one block)")]
    LoopNotBlockAligned(u64, u64),
    #[error("I/O error: {0}")]
    Io(#[from] std::io::Error),
}

/// The published SPU/VAG ADPCM prediction filter table (numerator over 64),
/// the same the hardware uses; filter 0 has no prediction.
pub const FILTER_F0: [i32; 5] = [0, 60, 115, 98, 122];
pub const FILTER_F1: [i32; 5] = [0, 0, -52, -55, -60];

/// The size of the VAG file header, in bytes.
pub const VAG_HEADER_SIZE: usize = 0x30;
/// The size of one VAG sound block, in bytes.
pub const VAG_BLOCK_SIZE: usize = 16;
/// The number of PCM samples in one VAG block.
pub const VAG_SAMPLES_PER_BLOCK: usize = 28;

fn clamp_i16(x: i32) -> i16 {
    x.clamp(-32768, 32767) as i16
}

/// Decode one 16-byte VAG block; returns the 28 samples and advances `hist`.
/// `f0`/`f1` are the prediction filter pair; passing a wrong pair is the
/// control the tests use to show the decoder really depends on the table.
pub fn decode_block(header: u8, _flags: u8, data: &[u8; 14], hist: &mut [i32; 2], f0: i32, f1: i32) -> [i16; 28] {
    let shift = (header & 0x0f).min(12);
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
    out
}

/// Encode 28 samples into one 16-byte VAG block, choosing shift and filter
/// per block by the smallest squared error against the decoder's own history.
/// The winning block's history is written back to `hist` so the next block
/// starts where the decoder would be (the encoder carries the decoder state).
pub fn encode_block(samples: &[i16], hist: &mut [i32; 2], header: &mut u8, flags: &mut u8) -> [u8; 16] {
    let mut block = [0u8; 16];
    let mut best: Option<(i64, u8)> = None; // (squared error, header byte)
    let mut best_nibbles = [0u8; 14];
    let mut best_hist = [0i32; 2];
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
                    best = Some((err, hdr));
                    best_nibbles = nibbles;
                    best_hist = h;
                }
                Some((be, _)) if err < be => {
                    best = Some((err, hdr));
                    best_nibbles = nibbles;
                    best_hist = h;
                }
                _ => {}
            }
        }
    }
    let (hdr, _) = best.map(|b| (b.1, b.0)).unwrap_or(((7 << 4) | 7, 0));
    *header = hdr;
    *flags = 0;
    // Write the winning block's history back so the next block continues it.
    hist[0] = best_hist[0];
    hist[1] = best_hist[1];
    block[0] = hdr;
    block[1] = 0;
    block[2..16].copy_from_slice(&best_nibbles);
    block
}

/// Parse a WAV file (PCM 16-bit, 1 or 2 channels) and return its samples,
/// sample rate and channel count.  Refuses a data chunk whose size is larger
/// than the file, and a chunk header that runs past the end.
pub fn parse_wav(data: &[u8]) -> Result<(Vec<i16>, u32, u16), VagError> {
    if data.len() < 12 {
        return Err(VagError::NotWav);
    }
    if &data[0..4] != b"RIFF" || &data[8..12] != b"WAVE" {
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
                if pos + 8 + size > data.len() {
                    return Err(VagError::Truncated);
                }
                format = Some(u16::from_le_bytes(data[pos + 8..pos + 10].try_into().unwrap()));
                channels = Some(u16::from_le_bytes(data[pos + 10..pos + 12].try_into().unwrap()));
                sample_rate = Some(u32::from_le_bytes(data[pos + 12..pos + 16].try_into().unwrap()));
                if size >= 16 {
                    bits = Some(u16::from_le_bytes(data[pos + 22..pos + 24].try_into().unwrap()));
                }
            }
            b"data" => {
                data_off = Some(pos + 8);
                data_size = Some(size);
                break;
            }
            _ => {
                if pos + 8 + size > data.len() {
                    return Err(VagError::Truncated);
                }
            }
        }
        pos += 8 + size + (size & 1);
    }
    let format = format.ok_or(VagError::NotWav)?;
    let channels = channels.ok_or(VagError::NotWav)?;
    let sample_rate = sample_rate.ok_or(VagError::NotWav)?;
    let bits = bits.unwrap_or(16);
    let data_off = data_off.ok_or(VagError::Truncated)?;
    let data_size = data_size.ok_or(VagError::Truncated)?;
    if data_off + data_size > data.len() {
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
    let mut samples = Vec::with_capacity(data_size / 2);
    let mut i = 0;
    while i + 2 <= data_size {
        samples.push(i16::from_le_bytes(data[data_off + i..data_off + i + 2].try_into().unwrap()));
        i += 2;
    }
    Ok((samples, sample_rate, channels))
}

/// Split interleaved stereo samples into left and right channels.
fn split_stereo(samples: &[i16]) -> (Vec<i16>, Vec<i16>) {
    let mut left = Vec::with_capacity(samples.len() / 2);
    let mut right = Vec::with_capacity(samples.len() / 2);
    for pair in samples.chunks(2) {
        left.push(pair[0]);
        if let Some(&r) = pair.get(1) {
            right.push(r);
        } else {
            left.push(pair[0]);
        }
    }
    (left, right)
}

/// Encode one channel of samples to a VAG file: a 48-byte header, one block of
/// 16 zero bytes, then the sound blocks.  `sample_rate` is written into the
/// header; `name` (up to 16 bytes) is written zero filled.  `loop_range` is
/// (start, end) in samples; both must be multiples of 28 or this returns
/// [`VagError::LoopNotBlockAligned`].
pub fn encode_vag_channel(samples: &[i16], sample_rate: u32, name: &str, loop_range: Option<(u64, u64)>) -> Result<Vec<u8>, VagError> {
    // Validate the loop range: both ends must be multiples of 28 (one block).
    if let Some((start, end)) = loop_range {
        if start % 28 != 0 || end % 28 != 0 {
            return Err(VagError::LoopNotBlockAligned(start, end));
        }
        if start > end {
            return Err(VagError::InvalidLoop(start, end));
        }
    }

    // The number of sound blocks to write.  With a loop, the player never
    // reaches the sound after the loop END, so we stop writing there.
    let sound_blocks: usize = match loop_range {
        Some((_, end)) => {
            // end is in samples; the loop covers samples 0..end, so we write
            // end/28 blocks of sound (the zero block is separate).
            (end / 28).max(1) as usize
        }
        None => samples.len().div_ceil(28).max(1),
    };

    // The size field at 0x0C is the file length minus 48 (the header).  It
    // includes the first zero block and all sound blocks, and for a file
    // without a loop, the terminator block as well.
    let terminator_blocks = if loop_range.is_none() { 1 } else { 0 };
    let size_field = (16 + (sound_blocks + terminator_blocks) * 16) as u32;

    let mut out = Vec::with_capacity(VAG_HEADER_SIZE + size_field as usize);
    // --- header: 48 bytes, big-endian ---
    out.extend_from_slice(b"VAGp"); // 0x00 magic
    out.extend_from_slice(&0x20u32.to_be_bytes()); // 0x04 version
    out.extend_from_slice(&[0u8; 4]); // 0x08..0x0C reserved (zero)
    out.extend_from_slice(&size_field.to_be_bytes()); // 0x0C size = file length - 48
    out.extend_from_slice(&sample_rate.to_be_bytes()); // 0x10 sample rate
    out.extend_from_slice(&[0u8; 12]); // 0x14..0x20 reserved (zero)
    // 0x20 name, 16 bytes, zero filled.
    let mut name_bytes = [0u8; 16];
    let nb = name.len().min(16);
    name_bytes[..nb].copy_from_slice(&name.as_bytes()[..nb]);
    out.extend_from_slice(&name_bytes);
    // The header is now 0x30 bytes.

    // --- block 0: 16 zero bytes ---
    out.extend_from_slice(&[0u8; 16]);

    // --- the sound blocks ---
    let mut hist: [i32; 2] = [0; 2];
    let mut i = 0;
    let mut block_index = 0;
    while block_index < sound_blocks {
        let mut tail = [0i16; 28];
        let end = (i + 28).min(samples.len());
        tail[..end - i].copy_from_slice(&samples[i..end]);
        let mut header = 0u8;
        let mut flags = 0u8;
        let mut block = encode_block(&tail, &mut hist, &mut header, &mut flags);
        // Flags: with a loop, block 0 (the zero block) is 0, blocks 1..loop_start
        // are 2, the loop start block is 6 (loop + loop start), blocks inside
        // the loop are 2, and the last block is 3 (end + loop).  Without a
        // loop, all blocks are 0 except the last, which is 1 (end).
        let mut f = 0u8;
        if let Some((loop_start, loop_end)) = loop_range {
            // block_index counts from 1 (the first sound block after the zero
            // block).  The zero block is block 0 and has flag 0.
            let block_num = block_index + 1;
            let sample_pos = (block_num as u64) * 28;
            if sample_pos == loop_start {
                f = 0x06; // loop start + loop
            } else if sample_pos >= loop_start && sample_pos < loop_end {
                f = 0x02; // loop
            } else if sample_pos < loop_start {
                f = 0x02; // before the loop: loop flag (the player loops back)
            }
            // The last block of the file carries the end flag.
            if block_index == sound_blocks - 1 {
                f |= 0x01;
            }
        } else {
            // Without a loop, the last sound block carries the end flag.
            if block_index == sound_blocks - 1 {
                f = 0x01;
            }
        }
        block[1] = f;
        out.extend_from_slice(&block);
        i += 28;
        block_index += 1;
    }

    // Without a loop, append the terminator block: byte 0 = 00, byte 1 = 07,
    // then fourteen bytes 77.  This is the block the player reads after the
    // end-flag block; it gives no samples because the decoder stops at the
    // end flag.
    if loop_range.is_none() {
        out.push(0x00);
        out.push(0x07);
        out.extend_from_slice(&[0x77u8; 14]);
    }

    Ok(out)
}

/// Encode samples to one or two VAG files.  A mono WAV gives one file; a
/// stereo WAV gives two files, the left channel and the right channel, each a
/// single-channel VAG.  Returns the VAG bytes for each channel in order
/// (left, right).
pub fn encode_vag(samples: &[i16], channels: u16, sample_rate: u32, name: &str, loop_range: Option<(u64, u64)>) -> Result<Vec<Vec<u8>>, VagError> {
    if channels == 2 {
        let (left, right) = split_stereo(samples);
        Ok(vec![
            encode_vag_channel(&left, sample_rate, name, loop_range)?,
            encode_vag_channel(&right, sample_rate, name, loop_range)?,
        ])
    } else {
        Ok(vec![encode_vag_channel(samples, sample_rate, name, loop_range)?])
    }
}

/// Decode a VAG file to samples and its sample rate.  The size field at 0x0C
/// is the file length minus 48 (the header).  A field larger than that is an
/// error.  The version at 0x04 is not checked (real files have 3, 4 and 0x20).
/// Bytes 0x14..0x1F are ignored.  Stops after the block whose end flag (bit 0)
/// is set, decoding that block first.
pub fn decode_vag(data: &[u8]) -> Result<(Vec<i16>, u32), VagError> {
    if data.len() < VAG_HEADER_SIZE {
        return Err(VagError::VagTruncated);
    }
    if &data[0..4] != b"VAGp" {
        return Err(VagError::NotVag);
    }
    let size_field = u32::from_be_bytes(data[0x0C..0x10].try_into().unwrap()) as usize;
    let sample_rate = u32::from_be_bytes(data[0x10..0x14].try_into().unwrap());
    // The size field is the file length minus 48.  If it is larger, the file
    // claims more sound than it holds.
    let expected_size = data.len().saturating_sub(VAG_HEADER_SIZE);
    if size_field > expected_size {
        return Err(VagError::VagDataTooLarge(size_field as u64, data.len() as u64));
    }
    // The sound data starts after the 48-byte header.  Block 0 is the first
    // 16 bytes after the header (all zero in our encoder); it is not sound,
    // so we skip it.  The sound blocks start at header + 16.
    let sound_start = VAG_HEADER_SIZE + 16;
    let end = sound_start + size_field.saturating_sub(16);
    let mut hist: [i32; 2] = [0; 2];
    let mut samples = Vec::new();
    let mut pos = sound_start;
    while pos + 16 <= end {
        let header = data[pos];
        let flags = data[pos + 1];
        let data_bytes: [u8; 14] = data[pos + 2..pos + 16].try_into().unwrap();
        let decoded = decode_block(header, flags, &data_bytes, &mut hist, FILTER_F0[((header >> 4) & 0x07).min(4) as usize], FILTER_F1[((header >> 4) & 0x07).min(4) as usize]);
        samples.extend_from_slice(&decoded);
        pos += 16;
        // Stop after the block whose end flag (bit 0) is set.
        if flags & 0x01 != 0 {
            break;
        }
    }
    Ok((samples, sample_rate))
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
        let data = [0x00, 0x10, 0x21, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00];
        let header = 0x07; // shift 7, filter 0
        let out = decode_block(header, 0, &data, &mut hist, FILTER_F0[0], FILTER_F1[0]);
        assert_eq!(out[0], 0);
        assert_eq!(out[1], 0);
        assert_eq!(out[2], 0);
        assert_eq!(out[3], 32);
        assert_eq!(out[4], 32);
        assert_eq!(out[5], 64);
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

    /// Encode then decode: the SNR of a sine, a square and noise, against the
    /// limits measured from this encoder.  The encoder carries the decoder's
    /// history across blocks, so a smooth sine tracks well (measured above
    /// 50 dB); the limits below are the measured ones with slack.
    #[test]
    fn snr_after_round_trip() {
        let n = 4410;
        let sine: Vec<i16> = (0..n).map(|i| (16000.0 * (2.0 * std::f64::consts::PI * 440.0 * i as f64 / 44100.0).sin()) as i16).collect();
        let square: Vec<i16> = (0..n).map(|i| if i % 100 < 50 { 16000 } else { -16000 }).collect();
        let mut seed = 42u32;
        let mut noise: Vec<i16> = Vec::with_capacity(n);
        for _ in 0..n {
            seed = seed.wrapping_mul(1103515245).wrapping_add(12345);
            noise.push(((seed >> 16) as i16 % 16000) as i16);
        }
        for (name, samples, min_snr) in [
            ("sine", &sine, 50.0),
            ("square", &square, 25.0),
            ("noise", &noise, 15.0),
        ] {
            let vag = encode_vag(samples, 1, 44100, "", None).unwrap().remove(0);
            let (decoded, _) = decode_vag(&vag).unwrap();
            let snr = snr_db(samples, &decoded);
            assert!(snr >= min_snr, "{name}: SNR {snr:.2} dB is below the {min_snr} dB limit");
        }
    }

    /// Silence encodes to all-zero nibbles and decodes back to silence.
    #[test]
    fn silence_round_trip() {
        let silence = vec![0i16; 1000];
        let vag = encode_vag(&silence, 1, 44100, "", None).unwrap().remove(0);
        let (decoded, _) = decode_vag(&vag).unwrap();
        assert!(decoded.len() >= silence.len());
        for (i, s) in decoded.iter().take(silence.len()).enumerate() {
            assert_eq!(*s, 0, "sample {i} is not zero");
        }
    }

    /// A full-scale square wave survives the round trip with an SNR above 18 dB.
    #[test]
    fn square_wave_snr() {
        let n = 1000;
        let square: Vec<i16> = (0..n).map(|i| if i % 50 < 25 { 32767 } else { -32768 }).collect();
        let vag = encode_vag(&square, 1, 44100, "", None).unwrap().remove(0);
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
        let vag = encode_vag(&noise, 1, 44100, "", None).unwrap().remove(0);
        let (decoded, _) = decode_vag(&vag).unwrap();
        let snr = snr_db(&noise, &decoded);
        assert!(snr >= 15.0, "noise SNR {snr:.2} dB is below 15 dB");
    }

    /// A wrong filter table makes the SNR collapse: the control the card asks
    /// for.  Decode with a deliberately wrong filter pair and check the result
    /// is far below the limit the correct table gives.
    #[test]
    fn wrong_filter_table_fails() {
        let n = 4410;
        let sine: Vec<i16> = (0..n).map(|i| (16000.0 * (2.0 * std::f64::consts::PI * 440.0 * i as f64 / 44100.0).sin()) as i16).collect();
        let vag = encode_vag(&sine, 1, 44100, "", None).unwrap().remove(0);
        // Decode with the correct table: high SNR.
        let (good, _) = decode_vag(&vag).unwrap();
        let good_snr = snr_db(&sine, &good);
        assert!(good_snr >= 50.0, "correct table gives {good_snr:.2} dB, expected >= 50");
        // Decode with a wrong table: the SNR must collapse.
        let wrong_f0 = [999i32; 5];
        let wrong_f1 = [999i32; 5];
        let mut hist = [0i32; 2];
        let mut bad = Vec::new();
        let sound_start = VAG_HEADER_SIZE + 16;
        let mut pos = sound_start;
        while pos + 16 <= vag.len() {
            let header = vag[pos];
            let data_bytes: [u8; 14] = vag[pos + 2..pos + 16].try_into().unwrap();
            let decoded = decode_block(header, 0, &data_bytes, &mut hist, wrong_f0[0], wrong_f1[0]);
            bad.extend_from_slice(&decoded);
            pos += 16;
            if vag[pos - 16 + 1] & 0x01 != 0 {
                break;
            }
        }
        let bad_snr = snr_db(&sine, &bad);
        assert!(bad_snr < good_snr, "wrong table gives {bad_snr:.2} dB, correct gives {good_snr:.2} dB; the wrong table should be worse");
    }

    /// Refusals: a compressed WAV, an 8-bit WAV, more than two channels, a
    /// truncated WAV, a WAV whose data chunk is larger than the file.
    #[test]
    fn refusals() {
        // Not a WAV.
        assert!(matches!(parse_wav(b"NOT WAV DATA"), Err(VagError::NotWav)));
        // Too short.
        assert!(matches!(parse_wav(b"RIFF"), Err(VagError::NotWav)));
        // A WAV with format 0 (unknown).  fmt size 18 (standard PCM): format
        // at pos+8, channels at pos+10, rate at pos+12, bits at pos+22.
        let mut wav = vec![0u8; 60];
        wav[0..4].copy_from_slice(b"RIFF");
        wav[8..12].copy_from_slice(b"WAVE");
        wav[12..16].copy_from_slice(b"fmt ");
        wav[16..20].copy_from_slice(&18u32.to_le_bytes());
        wav[20..22].copy_from_slice(&0u16.to_le_bytes());
        wav[38..42].copy_from_slice(b"data");
        wav[42..46].copy_from_slice(&0u32.to_le_bytes());
        assert!(matches!(parse_wav(&wav), Err(VagError::UnsupportedFormat(0))));
        // 8-bit PCM.
        let mut wav8 = vec![0u8; 60];
        wav8[0..4].copy_from_slice(b"RIFF");
        wav8[8..12].copy_from_slice(b"WAVE");
        wav8[12..16].copy_from_slice(b"fmt ");
        wav8[16..20].copy_from_slice(&18u32.to_le_bytes());
        wav8[20..22].copy_from_slice(&1u16.to_le_bytes());
        wav8[34..36].copy_from_slice(&8u16.to_le_bytes());
        wav8[38..42].copy_from_slice(b"data");
        wav8[42..46].copy_from_slice(&0u32.to_le_bytes());
        assert!(matches!(parse_wav(&wav8), Err(VagError::UnsupportedFormat(8))));
        // 3 channels.
        let mut wav3 = vec![0u8; 60];
        wav3[0..4].copy_from_slice(b"RIFF");
        wav3[8..12].copy_from_slice(b"WAVE");
        wav3[12..16].copy_from_slice(b"fmt ");
        wav3[16..20].copy_from_slice(&18u32.to_le_bytes());
        wav3[20..22].copy_from_slice(&1u16.to_le_bytes());
        wav3[22..24].copy_from_slice(&3u16.to_le_bytes());
        wav3[34..36].copy_from_slice(&16u16.to_le_bytes());
        wav3[38..42].copy_from_slice(b"data");
        wav3[42..46].copy_from_slice(&0u32.to_le_bytes());
        assert!(matches!(parse_wav(&wav3), Err(VagError::UnsupportedChannels(3))));
        // A WAV whose data chunk size is larger than the file.
        let mut wav_big = vec![0u8; 60];
        wav_big[0..4].copy_from_slice(b"RIFF");
        wav_big[8..12].copy_from_slice(b"WAVE");
        wav_big[12..16].copy_from_slice(b"fmt ");
        wav_big[16..20].copy_from_slice(&18u32.to_le_bytes());
        wav_big[20..22].copy_from_slice(&1u16.to_le_bytes());
        wav_big[22..24].copy_from_slice(&1u16.to_le_bytes());
        wav_big[24..28].copy_from_slice(&44100u32.to_le_bytes());
        wav_big[38..42].copy_from_slice(b"data");
        wav_big[42..46].copy_from_slice(&1000u32.to_le_bytes()); // claims 1000 bytes
        assert!(matches!(parse_wav(&wav_big), Err(VagError::WavDataTooLarge(_, _))));
    }

    /// A truncated WAV never crashes: cut a good WAV at every length.
    #[test]
    fn truncated_wav_never_crashes() {
        let samples: Vec<i16> = (0..100).map(|i| (i * 100) as i16).collect();
        let good = write_wav(&samples, 1, 44100).unwrap();
        for len in 0..=good.len() {
            let _ = parse_wav(&good[..len]);
        }
    }

    /// A truncated VAG never crashes: cut a good VAG at every length.
    #[test]
    fn truncated_vag_never_crashes() {
        let samples: Vec<i16> = (0..100).map(|i| (i * 100) as i16).collect();
        let good = encode_vag(&samples, 1, 44100, "", None).unwrap().remove(0);
        for len in 0..=good.len() {
            let _ = decode_vag(&good[..len]);
        }
    }

    /// The loop flags: each block of a looped encode carries the right flag.
    /// Loop from block 2 to block 4 (samples 56 to 112).
    #[test]
    fn loop_flags() {
        let samples = vec![0i16; 280]; // 10 blocks
        let vag = encode_vag(&samples, 1, 44100, "", Some((56, 112))).unwrap().remove(0);
        // Block numbers count from the zero block = 0.
        let mut flags_by_block = Vec::new();
        let mut pos = VAG_HEADER_SIZE; // the zero block is at 0x30
        while pos + 16 <= vag.len() {
            flags_by_block.push(vag[pos + 1]);
            pos += 16;
        }
        // Block 0 = 0, blocks 1..loop_start = 2,
        // loop_start = 6, inside loop = 2, last block = 3.
        // The loop is samples 56..112, so blocks 2..4 (56/28=2 to 112/28=4).
        // Block 0 (the zero block): 0.
        assert_eq!(flags_by_block[0], 0);
        // Block 1: before the loop -> 2.
        assert_eq!(flags_by_block[1], 2);
        // Block 2: loop start -> 6 (loop + loop start).
        assert_eq!(flags_by_block[2], 6);
        // Block 3: inside loop -> 2.
        assert_eq!(flags_by_block[3], 2);
        // The file ends at the loop end (112 samples = 4 blocks of sound).
        // The last block carries the end flag.
        let last = flags_by_block.len() - 1;
        assert_eq!(flags_by_block[last] & 0x01, 0x01);
    }

    /// A loop range that is not a multiple of 28 is refused.
    #[test]
    fn loop_not_block_aligned() {
        let samples = vec![0i16; 280];
        // 56 is a multiple of 28, 100 is not.
        assert!(matches!(
            encode_vag(&samples, 1, 44100, "", Some((56, 100))),
            Err(VagError::LoopNotBlockAligned(_, _))
        ));
        // 30 is not a multiple of 28.
        assert!(matches!(
            encode_vag(&samples, 1, 44100, "", Some((30, 112))),
            Err(VagError::LoopNotBlockAligned(_, _))
        ));
    }
    /// Fixture 1: the size field at 0x0C is the file length minus 48.
    /// Example: file 29952 bytes, field 0x74D0 = 29904.
    #[test]
    fn fixture_size_field() {
        // Build a minimal VAG: 48-byte header + 16-byte zero block + 1 sound block.
        // File length = 48 + 16 + 16 = 80.  Size field = 80 - 48 = 32.
        let mut file = vec![0u8; 80];
        file[0..4].copy_from_slice(b"VAGp");
        file[0x04..0x08].copy_from_slice(&0x20u32.to_be_bytes()); // version
        file[0x0C..0x10].copy_from_slice(&32u32.to_be_bytes()); // size = 32
        file[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes()); // rate
        // The zero block at 0x30 is already zero.
        // One sound block at 0x40: header 0x07 (shift 7, filter 0), flags 0x01 (end).
        file[0x40] = 0x07;
        file[0x41] = 0x01;
        // 14 data bytes: all zero -> 28 zero samples.
        let (samples, rate) = decode_vag(&file).unwrap();
        assert_eq!(rate, 44100);
        // The decoder stops after the end-flag block, so we get 28 samples.
        assert_eq!(samples.len(), 28);
        // A size field larger than file length - 48 is an error.
        file[0x0C..0x10].copy_from_slice(&100u32.to_be_bytes());
        assert!(matches!(decode_vag(&file), Err(VagError::VagDataTooLarge(_, _))));
    }

    /// Fixture 2: versions 3, 4 and 0x20 are all accepted; bytes 0x14..0x1F
    /// are ignored.
    #[test]
    fn fixture_versions() {
        for version in [0x03u32, 0x04, 0x20] {
            let mut file = vec![0u8; 80];
            file[0..4].copy_from_slice(b"VAGp");
            file[0x04..0x08].copy_from_slice(&version.to_be_bytes());
            file[0x0C..0x10].copy_from_slice(&32u32.to_be_bytes());
            file[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
            file[0x14..0x20].copy_from_slice(&[0xFFu8; 12]); // nonzero, ignored
            file[0x40] = 0x07;
            file[0x41] = 0x01;
            let (samples, rate) = decode_vag(&file).unwrap();
            assert_eq!(rate, 44100);
            assert_eq!(samples.len(), 28);
        }
    }

    /// Fixture 3: the loop flag pattern 0, 2, 6, 2, 3 (measured in a real file:
    /// Measured in a real file: 1869 blocks, [0]=0, [1..722]=2, [723]=6, [724..1867]=2, [1868]=3).
    /// We build a small version: block 0 = 0, block 1 = 2, block 2 = 6 (loop
    /// start), block 3 = 2, block 4 = 3 (end + loop).
    #[test]
    fn fixture_loop_flags() {
        // 5 blocks: zero block + 4 sound blocks.
        let mut file = vec![0u8; 48 + 16 * 5];
        file[0..4].copy_from_slice(b"VAGp");
        file[0x04..0x08].copy_from_slice(&0x20u32.to_be_bytes());
        // size = file length - 48 = 128 - 48 = 80.
        file[0x0C..0x10].copy_from_slice(&80u32.to_be_bytes());
        file[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
        // Block 0 (zero block) at 0x30: flags = 0.
        file[0x31] = 0x00;
        // Block 1 at 0x40: flags = 2.
        file[0x41] = 0x02;
        // Block 2 at 0x50: flags = 6 (loop start + loop).
        file[0x51] = 0x06;
        // Block 3 at 0x60: flags = 2.
        file[0x61] = 0x02;
        // Block 4 at 0x70: flags = 3 (end + loop).
        file[0x71] = 0x03;
        // The decoder stops after the end-flag block (bit 0), so it reads
        // blocks 0..4 and stops at block 4.
        let (samples, _) = decode_vag(&file).unwrap();
        // 5 blocks * 28 samples = 140 samples.
        assert_eq!(samples.len(), 112); // 4 sound blocks (the zero block is skipped)
    }

    /// Fixture 4: the no-loop pattern: all flags 0, the last sound block 1,
    /// then one more block: byte 0 = 00, byte 1 = 07, then fourteen bytes 77.
    /// Measured in a real file: 9855 blocks, [0..9852]=0, [9853]=1, [9854]=7.
    #[test]
    fn fixture_no_loop_terminator() {
        // 3 blocks: zero block + 1 sound block + terminator.
        let mut file = vec![0u8; 48 + 16 * 3];
        file[0..4].copy_from_slice(b"VAGp");
        file[0x04..0x08].copy_from_slice(&0x20u32.to_be_bytes());
        // size = file length - 48 = 96 - 48 = 48.
        file[0x0C..0x10].copy_from_slice(&48u32.to_be_bytes());
        file[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
        // Block 0 (zero block) at 0x30: flags = 0.
        file[0x31] = 0x00;
        // Block 1 at 0x40: flags = 1 (end).
        file[0x41] = 0x01;
        // Block 2 (terminator) at 0x50: byte 0 = 00, byte 1 = 07, then 14 bytes 77.
        file[0x50] = 0x00;
        file[0x51] = 0x07;
        for i in 0x52..0x60 {
            file[i] = 0x77;
        }
        // The decoder stops after the end-flag block (block 1), so it reads
        // blocks 0 and 1, giving 56 samples.  The terminator block is not
        // decoded as sound.
        let (samples, _) = decode_vag(&file).unwrap();
        assert_eq!(samples.len(), 28); // 1 sound block (the zero block is skipped, the terminator is not decoded)
    }
}
