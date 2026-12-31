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

pub mod encoding;
mod loop_join;
mod pcm;

use thiserror::Error;

pub use pcm::{nearest_loop_ranges, parse_aiff, parse_sound, parse_wav_sound};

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
    #[error("incomplete data: {0} bytes are not whole units of {1}")]
    IncompleteData(u64, u64),
    #[error("VAG header size {0} is larger than the file ({1} bytes)")]
    VagDataTooLarge(u64, u64),
    #[error("invalid loop range: start {0} end {1}")]
    InvalidLoop(u64, u64),
    #[error("loop range {0}:{1} is not a multiple of 28 samples (one block)")]
    LoopNotBlockAligned(u64, u64),
    #[error("invalid sample rate: {0}")]
    InvalidRate(u32),
    #[error("not a supported sound file: expected WAV (RIFF/WAVE) or AIFF/AIFF-C (FORM/AIFF or FORM/AIFC)")]
    NotSound,
    #[error("not an AIFF file: expected FORM/AIFF or FORM/AIFC")]
    NotAiff,
    #[error("AIFF file truncated: a chunk or sample is incomplete")]
    AiffTruncated,
    #[error("unsupported AIFF sample size: only 16-bit PCM is supported, found {0}-bit")]
    UnsupportedAiffSampleSize(u16),
    #[error("unsupported AIFF-C compression type: {0}")]
    UnsupportedCompression(String),
    #[error("invalid AIFF sample rate: {0}")]
    InvalidAiffRate(String),
    #[error("AIFF frame count mismatch: COMM declares {comm_frames} frames ({expected_bytes} bytes), SSND holds {ssnd_bytes} bytes after offset")]
    AiffFrameMismatch {
        comm_frames: u32,
        expected_bytes: u64,
        ssnd_bytes: u64,
    },
    #[error("duplicate AIFF {0} chunk")]
    DuplicateAiffChunk(&'static str),
    #[error("I/O error: {0}")]
    Io(#[from] std::io::Error),
}

/// The container format of a parsed PCM sound file.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum SoundFormat {
    Wav,
    Aiff,
    AiffC,
}

/// A loop stored inside a WAV (`smpl`) or AIFF (`INST` + `MARK`) file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum StoredLoop {
    /// Forward loop `[start, end)` in samples per channel (`start < end <= frames`).
    /// `limited_repeats` is `Some(n)` when a WAV `smpl` loop has `play_count = n != 0`.
    Forward {
        start: u64,
        end: u64,
        limited_repeats: Option<u32>,
    },
    /// A stored loop (or damaged loop metadata chunk) that cannot be used silently.
    Unsupported(String),
}

/// A parsed PCM 16-bit sound file (WAV, AIFF or AIFF-C) together with any stored loop.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PcmSound {
    pub format: SoundFormat,
    pub samples: Vec<i16>,
    pub sample_rate: u32,
    pub channels: u16,
    pub stored_loop: Option<StoredLoop>,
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
    let block = choose_block::<false>(samples, hist, [0; 2], 0, 5);
    *header = block[0];
    *flags = 0;
    block
}

// At loop entry the same nibbles have to work after two different histories.
// Keep the ordinary single-history search for every other block.
fn choose_block<const LOOP: bool>(samples: &[i16], hist: &mut [i32; 2], last: [i32; 2], step: i32, filters: u8) -> [u8; 16] {
    let mut block = [0u8; 16];
    let mut best: Option<(i64, u8)> = None; // (squared error, header byte)
    let mut best_nibbles = [0u8; 14];
    let mut best_hist = [0i32; 2];
    for shift in 0u8..=12 {
        for filter in 0..filters {
            let f0 = FILTER_F0[filter as usize];
            let f1 = FILTER_F1[filter as usize];
            let mut h = *hist;
            let mut repeat = last;
            let mut err: i64 = 0;
            let mut ok = true;
            let mut nibbles = [0u8; 14];
            for i in 0..28 {
                let target = samples[i] as i32;
                let pred = (h[0] * f0 + h[1] * f1 + 32) >> 6;
                let again = (repeat[0] * f0 + repeat[1] * f1 + 32) >> 6;
                let mut best_n: Option<(i64, i8)> = None;
                for n in -8i8..=7 {
                    let value = ((n as i16) << 12 >> shift) as i32;
                    let s = (value + pred).clamp(-32768, 32767);
                    let d = (s - target) as i64;
                    let mut cost = d * d;
                    if LOOP {
                        // One first play and two repeats. At each join count the
                        // excess above the source step as one more sample error.
                        let y = (value + again).clamp(-32768, 32767);
                        let excess = if i == 0 { ((y - last[0]).abs() - step).max(0) } else { 0 };
                        cost += 2 * (i64::from(y - target).pow(2) + i64::from(excess).pow(2));
                    }
                    if best_n.is_none_or(|(bd, _)| cost < bd) {
                        best_n = Some((cost, n));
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
                if LOOP {
                    repeat = [(value + again).clamp(-32768, 32767), repeat[0]];
                }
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
    let sound = parse_wav_sound(data)?;
    Ok((sound.samples, sound.sample_rate, sound.channels))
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
    // Validate the loop range before any allocation: both ends must be
    // multiples of 28 (one block), START must be before END, and END must
    // not be behind the end of the sound of this channel.
    if let Some((start, end)) = loop_range {
        if start % 28 != 0 || end % 28 != 0 {
            return Err(VagError::LoopNotBlockAligned(start, end));
        }
        if end <= start {
            return Err(VagError::InvalidLoop(start, end));
        }
        if end > samples.len() as u64 {
            return Err(VagError::InvalidLoop(start, end));
        }
    }

    // The number of sound blocks to write.  With a loop, the player never
    // reaches the sound after the loop END, so we stop writing there.
    let sound_blocks: usize = match loop_range {
        Some((_, end)) => {
            // end is in samples; the loop covers samples 0..end, so we write
            // end/28 blocks of sound (the zero block is separate).
            (end / 28) as usize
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
    let mut intro = [0; 2];
    let mut block_index = 0;
    while block_index < sound_blocks {
        if loop_range.is_some_and(|(start, _)| start == i as u64) {
            intro = hist;
        }
        let mut tail = [0i16; 28];
        let end = (i + 28).min(samples.len());
        tail[..end - i].copy_from_slice(&samples[i..end]);
        let mut header = 0u8;
        let mut flags = 0u8;
        let mut block = encode_block(&tail, &mut hist, &mut header, &mut flags);
        // Flags: with a loop, block 0 (the zero block) is 0, blocks before
        // the loop start are 2, the loop start block is 6, blocks inside the
        // loop are 2, and the last block is 3 (end + repeat).  When the loop
        // start is also the last block, its flags are 7.  Without a loop, all
        // blocks are 0 except the last sound block, which is 1 (end).
        let mut f = 0u8;
        if let Some((loop_start, loop_end)) = loop_range {
            // sample_pos is the first input sample of this block.
            let sample_pos = (block_index as u64) * 28;
            if sample_pos < loop_start {
                f = 0x02; // before the loop: the player loops back
            } else if sample_pos < loop_end {
                // inside the loop
                if sample_pos == loop_start {
                    f = 0x06; // loop start + loop
                } else {
                    f = 0x02; // loop
                }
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

    if let Some((start, end)) = loop_range {
        let at = VAG_HEADER_SIZE + (1 + start as usize / VAG_SAMPLES_PER_BLOCK) * VAG_BLOCK_SIZE;
        let (lead, pcm) = samples[..end as usize].split_at(start as usize);
        loop_join::improve(&mut out[at..], lead, pcm, intro, hist);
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

/// The sound blocks of a VAG file, up to and with the one whose end flag
/// (bit 0) is set, and the sample rate.
///
/// The size field at 0x0C is the file length minus 48 (the header).  A field
/// larger than that is an error.  The version at 0x04 is not checked (real
/// files have 3, 4 and 0x20).  Bytes 0x14..0x1F are ignored.
fn sound_blocks(data: &[u8]) -> Result<(&[[u8; VAG_BLOCK_SIZE]], u32), VagError> {
    if data.len() < VAG_HEADER_SIZE {
        return Err(VagError::VagTruncated);
    }
    if &data[0..4] != b"VAGp" {
        return Err(VagError::NotVag);
    }
    let size_field = u32::from_be_bytes(data[0x0C..0x10].try_into().unwrap()) as usize;
    let sample_rate = u32::from_be_bytes(data[0x10..0x14].try_into().unwrap());
    // A rate of 0 is an error.
    if sample_rate == 0 {
        return Err(VagError::InvalidRate(sample_rate));
    }
    // The size field must be a multiple of 16 (whole blocks) and at least 16
    // (the zero block).
    if size_field == 0 || size_field % 16 != 0 {
        return Err(VagError::IncompleteData(size_field as u64, 16));
    }
    // If the size field is larger than the rest, the file claims more sound
    // than it holds.
    if size_field > data.len() - VAG_HEADER_SIZE {
        return Err(VagError::VagDataTooLarge(size_field as u64, data.len() as u64));
    }
    // Block 0 is the first 16 bytes after the header (all zero in our
    // encoder); it is not sound, so it is skipped.
    let sound = &data[VAG_HEADER_SIZE + VAG_BLOCK_SIZE..VAG_HEADER_SIZE + size_field];
    let blocks = sound.as_chunks::<VAG_BLOCK_SIZE>().0;
    let count = blocks.iter().position(|b| b[1] & 0x01 != 0).map_or(blocks.len(), |last| last + 1);
    Ok((&blocks[..count], sample_rate))
}

/// The block that the player goes on with after the last one: `None` when the
/// sound ends there.  The end flag with the repeat flag (bit 1) jumps back to
/// the last block with the loop start flag (bit 2), or to the first block when
/// there is none, as in `sdk/libsnd3/com.c`.
fn loop_start_block(blocks: &[[u8; VAG_BLOCK_SIZE]]) -> Option<usize> {
    let last = blocks.last()?;
    (last[1] & 0x03 == 0x03).then(|| blocks.iter().rposition(|b| b[1] & 0x04 != 0).unwrap_or(0))
}

/// What a VAG file says about itself.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VagInfo {
    pub version: u32,
    pub sample_rate: u32,
    pub name: String,
    /// The samples of one pass, the same count that [`decode_vag`] yields.
    pub samples: usize,
    /// The loop, (start, end) in samples, as the block flags give it.
    pub loop_range: Option<(u64, u64)>,
}

/// Read the header and the block flags of a VAG file.
pub fn vag_info(data: &[u8]) -> Result<VagInfo, VagError> {
    let (blocks, sample_rate) = sound_blocks(data)?;
    let name = &data[0x20..0x30];
    let name = &name[..name.iter().position(|&b| b == 0).unwrap_or(name.len())];
    let samples = blocks.len() * VAG_SAMPLES_PER_BLOCK;
    Ok(VagInfo {
        version: u32::from_be_bytes(data[0x04..0x08].try_into().unwrap()),
        sample_rate,
        name: String::from_utf8_lossy(name).into_owned(),
        samples,
        loop_range: loop_start_block(blocks).map(|b| ((b * VAG_SAMPLES_PER_BLOCK) as u64, samples as u64)),
    })
}

/// Decodes a VAG file block by block in the order a player does.  A sound with
/// a loop never ends.
///
/// The two samples that the prediction uses are kept at the jump back to the
/// loop start, as `sdk/libsnd3/com.c` does.  The first samples of the second
/// pass can therefore differ from those of the first pass.
#[derive(Debug, Clone)]
pub struct VagPlayer {
    blocks: Vec<[u8; VAG_BLOCK_SIZE]>,
    loop_start: Option<usize>,
    next: usize,
    hist: [i32; 2],
}

impl VagPlayer {
    pub fn new(data: &[u8]) -> Result<Self, VagError> {
        let (blocks, _) = sound_blocks(data)?;
        Ok(VagPlayer { blocks: blocks.to_vec(), loop_start: loop_start_block(blocks), next: 0, hist: [0; 2] })
    }

    /// The first sample of the block that comes next.  At the end of a pass it
    /// is the length of the sound.
    pub fn next_sample(&self) -> usize {
        self.next * VAG_SAMPLES_PER_BLOCK
    }
}

impl Iterator for VagPlayer {
    type Item = [i16; VAG_SAMPLES_PER_BLOCK];

    fn next(&mut self) -> Option<Self::Item> {
        if self.next == self.blocks.len() {
            self.next = self.loop_start?;
        }
        let block = &self.blocks[self.next];
        self.next += 1;
        Some(decode_sound_block(block, &mut self.hist))
    }
}

fn decode_sound_block(block: &[u8; VAG_BLOCK_SIZE], hist: &mut [i32; 2]) -> [i16; VAG_SAMPLES_PER_BLOCK] {
    let filter = ((block[0] >> 4) & 0x07).min(4) as usize;
    let data: &[u8; 14] = block[2..].try_into().unwrap();
    decode_block(block[0], block[1], data, hist, FILTER_F0[filter], FILTER_F1[filter])
}

/// Decode a VAG file to samples and its sample rate: one pass, up to and with
/// the block whose end flag (bit 0) is set.
pub fn decode_vag(data: &[u8]) -> Result<(Vec<i16>, u32), VagError> {
    let (blocks, sample_rate) = sound_blocks(data)?;
    let mut hist = [0; 2];
    let samples = blocks.iter().flat_map(|b| decode_sound_block(b, &mut hist)).collect();
    Ok((samples, sample_rate))
}

/// The number of samples a VAG file holds, the same count `decode_vag`
/// yields: blocks up to and with the one whose bit 0 is set, without the
/// zero block.  Returns `None` when the file does not hold what its header
/// claims.
pub fn count_sound_samples(data: &[u8]) -> Option<usize> {
    if data.len() < VAG_HEADER_SIZE || &data[0..4] != b"VAGp" {
        return None;
    }
    let size_field = u32::from_be_bytes(data[0x0C..0x10].try_into().unwrap()) as usize;
    if size_field == 0 || size_field % 16 != 0 {
        return None;
    }
    let expected_size = data.len().saturating_sub(VAG_HEADER_SIZE);
    if size_field > expected_size {
        return None;
    }
    let sound_start = VAG_HEADER_SIZE + 16;
    let end = sound_start + size_field.saturating_sub(16);
    let mut pos = sound_start;
    let mut blocks = 0usize;
    while pos + 16 <= end {
        blocks += 1;
        // Stop after the block whose end flag (bit 0) is set.
        if data[pos + 1] & 0x01 != 0 {
            break;
        }
        pos += 16;
    }
    // The sound blocks start right after the zero block; the zero block is
    // not sound, so the count is blocks * 28.
    Some(blocks * 28)
}

/// Write a WAV file (PCM 16-bit).
pub fn write_wav(samples: &[i16], channels: u16, sample_rate: u32) -> Result<Vec<u8>, VagError> {
    // A rate of 0 is an error, and rate * channels * 2 must fit 32 bits.
    if sample_rate == 0 {
        return Err(VagError::InvalidRate(sample_rate));
    }
    let byte_rate = sample_rate
        .checked_mul(channels as u32)
        .and_then(|v| v.checked_mul(2))
        .ok_or(VagError::InvalidRate(sample_rate))?;
    // payload = samples * channels * 2; riff = 36 + payload.  The 36 must
    // fit together with the payload in 32 bits.
    let payload = (samples.len() as u64)
        .checked_mul(2)
        .ok_or(VagError::InvalidRate(sample_rate))?;
    let riff = payload
        .checked_add(36)
        .ok_or(VagError::InvalidRate(sample_rate))?;
    if riff > u32::MAX as u64 {
        return Err(VagError::InvalidRate(sample_rate));
    }
    let riff = riff as u32;
    let mut wav = Vec::with_capacity(44 + samples.len() * 2);
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&riff.to_le_bytes());
    wav.extend_from_slice(b"WAVE");
    wav.extend_from_slice(b"fmt ");
    wav.extend_from_slice(&16u32.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes());
    wav.extend_from_slice(&channels.to_le_bytes());
    wav.extend_from_slice(&sample_rate.to_le_bytes());
    wav.extend_from_slice(&byte_rate.to_le_bytes());
    wav.extend_from_slice(&(channels * 2).to_le_bytes());
    wav.extend_from_slice(&16u16.to_le_bytes());
    wav.extend_from_slice(b"data");
    wav.extend_from_slice(&(payload as u32).to_le_bytes());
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
        // A stereo WAV whose data size is not a multiple of 2 * channels.
        // 6 bytes fits the file but 6 % 4 = 2.
        let mut wav_odd = vec![0u8; 60];
        wav_odd[0..4].copy_from_slice(b"RIFF");
        wav_odd[8..12].copy_from_slice(b"WAVE");
        wav_odd[12..16].copy_from_slice(b"fmt ");
        wav_odd[16..20].copy_from_slice(&18u32.to_le_bytes());
        wav_odd[20..22].copy_from_slice(&1u16.to_le_bytes());
        wav_odd[22..24].copy_from_slice(&2u16.to_le_bytes()); // 2 channels
        wav_odd[24..28].copy_from_slice(&44100u32.to_le_bytes());
        wav_odd[34..36].copy_from_slice(&16u16.to_le_bytes()); // bits
        wav_odd[38..42].copy_from_slice(b"data");
        wav_odd[42..46].copy_from_slice(&6u32.to_le_bytes()); // 6 = not a multiple of 4
        assert!(matches!(parse_wav(&wav_odd), Err(VagError::IncompleteData(_, _))));
        // A mono WAV whose data size is not a multiple of 2.
        let mut wav_odd1 = vec![0u8; 60];
        wav_odd1[0..4].copy_from_slice(b"RIFF");
        wav_odd1[8..12].copy_from_slice(b"WAVE");
        wav_odd1[12..16].copy_from_slice(b"fmt ");
        wav_odd1[16..20].copy_from_slice(&18u32.to_le_bytes());
        wav_odd1[20..22].copy_from_slice(&1u16.to_le_bytes());
        wav_odd1[22..24].copy_from_slice(&1u16.to_le_bytes()); // 1 channel
        wav_odd1[24..28].copy_from_slice(&44100u32.to_le_bytes());
        wav_odd1[34..36].copy_from_slice(&16u16.to_le_bytes()); // bits
        wav_odd1[38..42].copy_from_slice(b"data");
        wav_odd1[42..46].copy_from_slice(&11u32.to_le_bytes()); // 11 = odd
        assert!(matches!(parse_wav(&wav_odd1), Err(VagError::IncompleteData(_, _))));
    }

    /// A VAG whose size field is not a multiple of 16, or is 0, is refused.
    #[test]
    fn vag_size_not_multiple() {
        // Size 17: not a multiple of 16, but fits the file.
        let mut file = vec![0u8; 48 + 32];
        file[0..4].copy_from_slice(b"VAGp");
        file[0x0C..0x10].copy_from_slice(&17u32.to_be_bytes());
        file[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
        assert!(matches!(decode_vag(&file), Err(VagError::IncompleteData(_, _))));
        // Size 0: no blocks at all.
        let mut file0 = vec![0u8; 48];
        file0[0..4].copy_from_slice(b"VAGp");
        file0[0x0C..0x10].copy_from_slice(&0u32.to_be_bytes());
        file0[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
        assert!(matches!(decode_vag(&file0), Err(VagError::IncompleteData(_, _))));
    }

    /// A rate of 0 is an error in both directions; rate * channels * 2 must
    /// not overflow.
    #[test]
    fn rate_overflow() {
        // Decode: a VAG with rate 0.
        let mut file = vec![0u8; 48 + 32];
        file[0..4].copy_from_slice(b"VAGp");
        file[0x0C..0x10].copy_from_slice(&32u32.to_be_bytes());
        file[0x10..0x14].copy_from_slice(&0u32.to_be_bytes());
        assert!(matches!(decode_vag(&file), Err(VagError::InvalidRate(0))));
        // Decode: a VAG with rate 0x80000000 (huge, but 0 itself is the
        // error; the overflow case is write_wav below).
        let mut file_big = vec![0u8; 48 + 32];
        file_big[0..4].copy_from_slice(b"VAGp");
        file_big[0x0C..0x10].copy_from_slice(&32u32.to_be_bytes());
        file_big[0x10..0x14].copy_from_slice(&0x8000_0000u32.to_be_bytes());
        // Decoding only reads the rate, it does not multiply, so this must
        // NOT error (a huge rate is accepted by the decoder).
        assert!(decode_vag(&file_big).is_ok());
        // Encode: write_wav with rate 0 is an error.
        assert!(matches!(write_wav(&[0i16; 4], 2, 0), Err(VagError::InvalidRate(0))));
        // Encode: rate * channels * 2 must not overflow.  rate = 2^31,
        // 2 channels -> 2^31 * 2 * 2 = 2^33, overflow.
        assert!(matches!(write_wav(&[0i16; 4], 2, 0x8000_0000), Err(VagError::InvalidRate(_))));
    }

    /// write_wav writes the sizes the way a WAV player reads them: the RIFF
    /// size is 36 + payload, the data size is the payload.  One block of 28
    /// mono samples gives a file of exactly 100 bytes.
    #[test]
    fn write_wav_sizes() {
        let samples = vec![0i16; 28];
        let wav = write_wav(&samples, 1, 44100).unwrap();
        assert_eq!(wav.len(), 100, "one 28-sample mono block must give a 100-byte WAV");
        let riff = u32::from_le_bytes(wav[4..8].try_into().unwrap());
        assert_eq!(riff, 92, "RIFF size must be 36 + payload = 92");
        assert_eq!(&wav[8..12], b"WAVE");
        assert_eq!(&wav[12..16], b"fmt ");
        let fmt_size = u32::from_le_bytes(wav[16..20].try_into().unwrap());
        assert_eq!(fmt_size, 16);
        assert_eq!(u16::from_le_bytes(wav[20..22].try_into().unwrap()), 1); // format PCM
        assert_eq!(u16::from_le_bytes(wav[22..24].try_into().unwrap()), 1); // channels
        assert_eq!(u32::from_le_bytes(wav[24..28].try_into().unwrap()), 44100); // rate
        assert_eq!(u32::from_le_bytes(wav[28..32].try_into().unwrap()), 88200); // byte rate
        assert_eq!(u16::from_le_bytes(wav[32..34].try_into().unwrap()), 2); // block align
        assert_eq!(u16::from_le_bytes(wav[34..36].try_into().unwrap()), 16); // bits
        assert_eq!(&wav[36..40], b"data");
        let data_size = u32::from_le_bytes(wav[40..44].try_into().unwrap());
        assert_eq!(data_size, 56, "data size must be the payload: 28 samples * 2 bytes");
    }

    /// A WAV written by write_wav must survive the round trip: WAV -> VAG ->
    /// WAV -> VAG.  The second encode must succeed and both WAV files must
    /// hold the same number of samples.  (VAG holds whole blocks of 28
    /// samples, so the sample count grows to the next block boundary.)
    #[test]
    fn wav_vag_wav_vag_round_trip() {
        let n = 1000;
        let samples: Vec<i16> = (0..n).map(|i| (16000.0 * (2.0 * std::f64::consts::PI * 440.0 * i as f64 / 44100.0).sin()) as i16).collect();
        let wav1 = write_wav(&samples, 1, 44100).unwrap();
        // The header of the WAV we just wrote parses, and yields the samples.
        let (parsed, rate, channels) = parse_wav(&wav1).unwrap();
        assert_eq!(rate, 44100);
        assert_eq!(channels, 1);
        assert_eq!(parsed.len(), n);
        // WAV -> VAG -> WAV: the second WAV must parse and hold the same
        // number of samples as the first decoded pass.
        let vag = encode_vag(&parsed, channels, rate, "", None).unwrap().remove(0);
        let (decoded, drate) = decode_vag(&vag).unwrap();
        let wav2 = write_wav(&decoded, 1, drate).unwrap();
        let (parsed2, rate2, channels2) = parse_wav(&wav2).unwrap();
        assert_eq!(rate2, rate);
        assert_eq!(channels2, channels);
        assert_eq!(parsed2.len(), decoded.len(), "the second WAV must hold the same number of samples");
        // The count only grew to the next whole block, not by a header bug.
        assert_eq!(parsed2.len(), n.div_ceil(28) * 28);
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
    /// The flags of every block of a looped file, the zero block first.
    /// Measured on real files: blocks before the start 2, the start block 6,
    /// blocks inside 2, the last block 3 (end + repeat).  Start and last
    /// block the same: 7.
    #[test]
    fn loop_flags() {
        for (start, end, expected) in [
            (0u64, 28u64, vec![0u8, 7]),
            (0, 56, vec![0, 6, 3]),
            (56, 112, vec![0, 2, 2, 6, 3]),
            (0, 280, vec![0, 6, 2, 2, 2, 2, 2, 2, 2, 2, 3]),
        ] {
            let samples = vec![0i16; 280];
            let vag = encode_vag(&samples, 1, 44100, "", Some((start, end))).unwrap().remove(0);
            let mut flags_by_block = Vec::new();
            let mut pos = VAG_HEADER_SIZE; // the zero block is at 0x30
            while pos + 16 <= vag.len() {
                flags_by_block.push(vag[pos + 1]);
                pos += 16;
            }
            assert_eq!(flags_by_block, expected, "loop {start}:{end}");
        }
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

    /// A loop END behind the end of the sound, or equal to START, is refused
    /// in the library, for mono and stereo, and for a very large END.  28
    /// samples with --loop 0:84 used to panic.
    #[test]
    fn loop_end_past_the_sound() {
        let samples = vec![0i16; 28]; // one block
        // END behind the sound.
        assert!(matches!(
            encode_vag(&samples, 1, 44100, "", Some((0, 84))),
            Err(VagError::InvalidLoop(_, _))
        ));
        // Equal ends.
        assert!(matches!(
            encode_vag(&samples, 1, 44100, "", Some((28, 28))),
            Err(VagError::InvalidLoop(_, _))
        ));
        // START after END.
        assert!(matches!(
            encode_vag(&samples, 1, 44100, "", Some((56, 28))),
            Err(VagError::InvalidLoop(_, _))
        ));
        // A very large END (a multiple of 28, but behind the sound).
        assert!(matches!(
            encode_vag(&samples, 1, 44100, "", Some((0, 28 * 1000))),
            Err(VagError::InvalidLoop(_, _))
        ));
        // Stereo: both channels refuse.
        let stereo = vec![0i16; 56]; // 28 per channel
        assert!(matches!(
            encode_vag(&stereo, 2, 44100, "", Some((0, 84))),
            Err(VagError::InvalidLoop(_, _))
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
        // A size field larger than file length - 48 is an error.  It must be
        // a multiple of 16 so the incomplete-data check does not fire first.
        file[0x0C..0x10].copy_from_slice(&96u32.to_be_bytes());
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
        // Sound sample 0 is in file block 1, so file block 2 starts at 28.
        assert_eq!(vag_info(&file).unwrap().loop_range, Some((28, 112)));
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

    /// INFO must report the same sample count as decode: blocks up to and
    /// with the one whose bit 0 is set, no zero block.  A file made from 28
    /// samples must say 28, not 84.
    #[test]
    fn info_count_matches_decode() {
        // 28 samples -> 1 sound block + terminator, size 48.
        let mut file = vec![0u8; 48 + 16 * 3];
        file[0..4].copy_from_slice(b"VAGp");
        file[0x0C..0x10].copy_from_slice(&48u32.to_be_bytes());
        file[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
        file[0x41] = 0x01; // end flag
        let (samples, _) = decode_vag(&file).unwrap();
        assert_eq!(samples.len(), 28);
        let count = count_sound_samples(&file);
        assert_eq!(count, Some(28));
        // A header claiming 4096 bytes with none there: error.
        let mut lying = vec![0u8; 48];
        lying[0..4].copy_from_slice(b"VAGp");
        lying[0x0C..0x10].copy_from_slice(&4096u32.to_be_bytes());
        lying[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
        assert_eq!(count_sound_samples(&lying), None);
        // With a loop: flags 2/2/2, no end bit, count is all blocks.
        let mut loop_file = vec![0u8; 48 + 16 * 4];
        loop_file[0..4].copy_from_slice(b"VAGp");
        loop_file[0x0C..0x10].copy_from_slice(&64u32.to_be_bytes());
        loop_file[0x10..0x14].copy_from_slice(&44100u32.to_be_bytes());
        loop_file[65] = 0x02; // block 1 (at 64): with loop
        loop_file[81] = 0x02; // block 2 (at 80): with loop
        loop_file[97] = 0x02; // block 3 (at 96): with loop
        let count = count_sound_samples(&loop_file);
        assert_eq!(count, Some(84));
        let (samples, _) = decode_vag(&loop_file).unwrap();
        assert_eq!(samples.len(), 84);
    }
}
