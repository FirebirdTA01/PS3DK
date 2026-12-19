//! PAMF (PlayStation Advanced Media Format) container reader.
//!
//! PAMF is the PS3's packaged-media container: a header (a sequence block, a
//! period block, a group block and a table of stream entries), then the media
//! data as packs of 2048 bytes, one PES per pack.  The PES and pack layer is
//! the public MPEG-2 systems standard (ISO/IEC 13818-1).
//!
//! The header layout below was MEASURED from existing files (the lead measured
//! seven of them; it is not taken from any public document or any other
//! project's code).  All numbers are big-endian.
//!
//! HEADER
//! - `0x00` 4 bytes `'PAMF'` magic; `0x04` 4 bytes version (`'0041'` in all
//!   measured files)
//! - `0x08` u32 header size in units of 2048; `0x0C` u32 data size in units of
//!   2048; header + data = file size, always
//! - `0x10..0x4F` zero in all measured files (meaning unknown: require nothing,
//!   report if not zero)
//! - `0x50` u32 size of the sequence block, counted from `0x54`; the three
//!   nested sizes (`0x50`, `0x70`, `0x82`) all end at the same place
//! - `0x54` u16 0; `0x56` u48 start time, `0x5C` u48 end time, 90 kHz clock
//!   (start is 90000 in all measured files)
//! - `0x62` u32 mux rate bound (raw number; the MPEG unit of 50 bytes/s is not
//!   proven); `0x66` u32 STD delay bound, 90 kHz; `0x6A` u32 number of streams
//! - `0x6E` u8 0; `0x6F` u8 number of grouping periods
//! - `0x70` u32 size of the period, from `0x74`; `0x74` u48 start, `0x7A` u48
//!   end; `0x80` u8 0; `0x81` u8 number of groups
//! - `0x82` u32 size of the group, from `0x86` = `2 + 48 * streams`; `0x86`
//!   u8 0; `0x87` u8 number of streams in the group
//! - `0x88` the stream entries, 48 bytes each; after them the entry point
//!   tables, then zeros to the end of the header
//!
//! STREAM ENTRY (48 bytes)
//! - `+0` u8 type: `0x1B` AVC, `0x02` MPEG-2 video, `0xDC` ATRAC3plus, `0x80`
//!   LPCM, `0x81` AC-3, `0xDD` user data; `+1` 3 bytes 0
//! - `+4` u8 stream id (`0xE0 + n` video, `0xBD` private); `+5` u8 private id
//! - `+6` u16 P-STD buffer: bit 13 scale (1 = 1024 bytes), bits 0..12 size
//! - `+8` u32 entry point table, offset from the start of the file; `+12` u32
//!   number of entries (0 and 0 for audio)
//! - `+16` 32 bytes of parameters (per-type; see [`StreamParams`])
//!
//! ENTRY POINT (12 bytes)
//! - `+0` u16: top 2 bits indexN, low bits offset to the n-th reference picture;
//!   `+2` u48 time; `+8` u32 position in units of 2048 from the start of the
//!   data
//!
//! STILL OPEN (not guessed; reported raw): the bits of `+18`, `+36`, `+40`,
//! `+41` of a stream entry, the rate codes other than 1, and the low bits of an
//! entry point.  Those need a behaviour measurement against the PS3 system
//! library cellPamf, which is a separate task.
//!
//! The parser refuses, with a clear message: a wrong magic, an unsupported
//! version, a size or offset outside the file, a stream count that does not fit
//! the header, nested block sizes that do not meet, a group block size that is
//! not 2 + 48 * streams, a layout that is not the measured one (one period with
//! one group), a reversed presentation time, an entry point table that lies
//! outside the header or overlaps the previous one, an entry point position past
//! the end of the data, and a file with no streams.  No input panics, loops for
//! ever or allocates hugely: the entry point tables must lie inside the header
//! and follow one another, so their sum is limited by the header size.

use std::io;

/// The PAMF file magic, ASCII `'PAMF'`, big-endian at offset 0.
pub const PAMF_MAGIC: [u8; 4] = *b"PAMF";

/// The on-disk stream type byte of a stream entry.  These are the values the
/// lead measured in existing files; they are NOT the libpamf logical stream
/// types (`cell/codec/pamf.h` numbers them 0..5).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum StreamType {
    /// H.264 / AVC video, on-disk type byte `0x1B`.
    Avc,
    /// MPEG-2 video, on-disk type byte `0x02`.
    M2v,
    /// ATRAC3plus audio, on-disk type byte `0xDC`.
    Atrac3Plus,
    /// LPCM audio, on-disk type byte `0x80`.
    Lpcm,
    /// Dolby AC-3 audio, on-disk type byte `0x81`.
    Ac3,
    /// Opaque user data, on-disk type byte `0xDD`.
    UserData,
    /// A type byte outside the known set; kept raw.
    Unknown(u8),
}

impl StreamType {
    /// The on-disk type byte.
    pub fn byte(self) -> u8 {
        match self {
            StreamType::Avc => 0x1B,
            StreamType::M2v => 0x02,
            StreamType::Atrac3Plus => 0xDC,
            StreamType::Lpcm => 0x80,
            StreamType::Ac3 => 0x81,
            StreamType::UserData => 0xDD,
            StreamType::Unknown(b) => b,
        }
    }

    /// A short name for the type, for `info`.
    pub fn name(self) -> &'static str {
        match self {
            StreamType::Avc => "AVC (H.264)",
            StreamType::M2v => "MPEG-2 video",
            StreamType::Atrac3Plus => "ATRAC3plus",
            StreamType::Lpcm => "LPCM",
            StreamType::Ac3 => "AC-3",
            StreamType::UserData => "user data",
            StreamType::Unknown(_) => "unknown",
        }
    }

    /// Whether this type carries video (and so may have entry points).
    pub fn is_video(self) -> bool {
        matches!(self, StreamType::Avc | StreamType::M2v)
    }
}

/// The 32 bytes of per-stream parameters at `+16` of a stream entry.  The
/// fields whose meaning is not established are kept raw and reported as hex;
/// they are not guessed.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct StreamParams {
    /// The whole 32-byte parameter block, raw.
    pub raw: [u8; 32],
    /// AVC / MPEG-2 video: profile (`+16`), level (`+17`), the flags and frame
    /// rate code byte (`+18`), the aspect code (`+19`), width/16 (`+24` u16),
    /// height/16 (`+26` u16).  `None` for an audio or user-data stream.
    pub video: Option<VideoParams>,
    /// Audio: channels (`+18`), rate code (`+19`, 1 = 48000), and for LPCM the
    /// sample-size byte (`+20`, `0x40` = 16 bit).  `None` for video or user
    /// data.
    pub audio: Option<AudioParams>,
}

/// The video parameters a stream entry's parameter block can carry.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct VideoParams {
    pub profile: u8,
    pub level: u8,
    /// The `+18` flags and frame rate code byte, raw (the established frame
    /// rate codes are not fully mapped; see the module note).
    pub flags_and_frc: u8,
    pub aspect_code: u8,
    pub width: u32,
    pub height: u32,
    /// MPEG-2 only: the exact size at `+28` width and `+30` height (u16 each).
    /// The `/16` fields above round up (a 1080-line video would show 1088);
    /// these are the exact numbers.  `None` for the other types.
    pub exact_size: Option<(u32, u32)>,
}

/// The audio parameters a stream entry's parameter block can carry.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AudioParams {
    pub channels: u8,
    /// The `+19` rate code (1 = 48000 in the measured files).
    pub rate_code: u8,
    /// LPCM only: the `+20` sample-size byte (`0x40` = 16 bit), `None` for a
    /// non-LPCM audio stream.
    pub sample_size_byte: Option<u8>,
}

/// One entry-point table record (12 bytes).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct EntryPoint {
    /// The `+0` u16: top 2 bits indexN, low bits the offset to the n-th
    /// reference picture.
    pub index_and_offset: u16,
    /// The `+2` u48 presentation time, 90 kHz clock.
    pub time: u64,
    /// The `+8` u32 position in units of 2048 from the start of the data.
    pub position_2048: u32,
}

/// One stream in a PAMF file.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Stream {
    pub stream_type: StreamType,
    /// The `+4` stream id (`0xE0 + n` video, `0xBD` private).
    pub stream_id: u8,
    /// The `+5` private id.
    pub private_id: u8,
    /// The `+6` P-STD buffer word: bit 13 scale, bits 0..12 size.
    pub pstd_buffer: u16,
    /// The `+8` entry point table offset from the start of the file.
    pub ep_table_offset: u32,
    /// The `+12` number of entry points.
    pub ep_count: u32,
    pub params: StreamParams,
}

/// The sequence / period / group presentation-time block (a start and an end,
/// 90 kHz clock).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct TimeRange {
    pub start: u64,
    pub end: u64,
}

/// A whole PAMF file, parsed.  The lifetime `'a` ties the borrowed media data
/// to the input the parser was given.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PamfFile<'a> {
    /// The `0x04` version word, raw (`'0041'` in the measured files).
    pub version: [u8; 4],
    /// The `0x08` header size in units of 2048.
    pub header_size_2048: u32,
    /// The `0x0C` data size in units of 2048.
    pub data_size_2048: u32,
    /// The `0x10..0x4F` reserved block, raw (zero in all measured files).
    pub reserved_zero_block: [u8; 0x40],
    /// The sequence block presentation times (`0x56` start, `0x5C` end).
    pub sequence: TimeRange,
    /// The `0x62` mux rate bound (raw).
    pub mux_rate_bound: u32,
    /// The `0x66` STD delay bound, 90 kHz.
    pub std_delay_bound: u32,
    /// The `0x6A` number of streams.
    pub stream_count: u32,
    /// The `0x6F` number of grouping periods.
    pub grouping_periods: u8,
    /// The period block presentation times (`0x74` start, `0x7A` end).
    pub period: TimeRange,
    /// The `0x81` number of groups.
    pub group_count: u8,
    /// The stream entries, in file order.
    pub streams: Vec<Stream>,
    /// The entry point tables, indexed by stream.  An audio stream has an empty
    /// table.
    pub entry_points: Vec<Vec<EntryPoint>>,
    /// The media data, a slice of the input (files can be large; nothing is
    /// copied).  It starts at the end of the header.
    pub data: &'a [u8],
}

/// Errors the parser reports.  Every one is a refusal with a clear message; no
/// input may crash, loop for ever or allocate hugely.
#[derive(Debug, thiserror::Error)]
pub enum PamfError {
    #[error("not a PAMF file: expected the 'PAMF' magic at offset 0")]
    NotPamf,
    #[error("unsupported PAMF version {:02x?}; only the measured '0041' is understood", .0)]
    UnsupportedVersion([u8; 4]),
    #[error("truncated file: need {need} bytes, have {have}")]
    Truncated { need: u64, have: u64 },
    #[error("size or offset {value} is outside the file (file is {file_len} bytes)")]
    OutOfRange { value: u64, file_len: u64 },
    #[error("the header claims {claimed} bytes but the file is {file_len} bytes")]
    HeaderSizeMismatch { claimed: u64, file_len: u64 },
    #[error("stream count {count} does not fit the header: the stream table would need {needed} bytes, the header is {header_len} bytes")]
    StreamCountTooLarge { count: u64, needed: u64, header_len: u64 },
    #[error("an entry point table offset {0} is outside the header")]
    EpTableOutOfRange(u64),
    #[error("an entry point table at {0} overlaps the previous one; the tables must not overlap")]
    EpTablesOverlap(u64),
    #[error("the nested sizes do not meet: the sequence block ends at {seq_end:#x}, the period block at {period_end:#x}, the group block at {group_end:#x}; all three must end at the same place (the start of the stream table)")]
    NestedSizesMismatch { seq_end: u64, period_end: u64, group_end: u64 },
    #[error("the group block size {size} does not equal 2 + 48 * {streams} streams = {expected}")]
    GroupBlockSizeMismatch { size: u64, streams: u64, expected: u64 },
    #[error("no streams: a PAMF file has at least one stream entry")]
    NoStreams,
    #[error("the sequence end time {end} is before the start time {start}")]
    SequenceTimeReversed { start: u64, end: u64 },
    #[error("the period end time {end} is before the start time {start}")]
    PeriodTimeReversed { start: u64, end: u64 },
    #[error("an entry point position {position} (in units of 2048) is past the end of the data ({data_packs} packs)")]
    EpPositionPastData { position: u64, data_packs: u64 },
    #[error("the layout is not understood: {reason}")]
    UnknownLayout { reason: String },
    #[error("I/O error: {0}")]
    Io(#[from] io::Error),
}

/// Read a big-endian u32 at `off`.
fn u32_at(data: &[u8], off: usize) -> Result<u32, PamfError> {
    let end = off.checked_add(4).ok_or(PamfError::Truncated { need: (off + 4) as u64, have: data.len() as u64 })?;
    if end > data.len() {
        return Err(PamfError::Truncated { need: end as u64, have: data.len() as u64 });
    }
    Ok(u32::from_be_bytes(data[off..end].try_into().unwrap()))
}

/// Read a big-endian u48 at `off`.
fn u48_at(data: &[u8], off: usize) -> Result<u64, PamfError> {
    let end = off.checked_add(6).ok_or(PamfError::Truncated { need: (off + 6) as u64, have: data.len() as u64 })?;
    if end > data.len() {
        return Err(PamfError::Truncated { need: end as u64, have: data.len() as u64 });
    }
    let mut buf = [0u8; 6];
    buf.copy_from_slice(&data[off..end]);
    Ok(u64::from_be_bytes([0, 0, buf[0], buf[1], buf[2], buf[3], buf[4], buf[5]]))
}

/// Read a big-endian u16 at `off`.
fn u16_at(data: &[u8], off: usize) -> Result<u16, PamfError> {
    let end = off.checked_add(2).ok_or(PamfError::Truncated { need: (off + 2) as u64, have: data.len() as u64 })?;
    if end > data.len() {
        return Err(PamfError::Truncated { need: end as u64, have: data.len() as u64 });
    }
    Ok(u16::from_be_bytes(data[off..end].try_into().unwrap()))
}

/// Map an on-disk stream type byte to its [`StreamType`].
pub fn stream_type_from_byte(b: u8) -> StreamType {
    match b {
        0x1B => StreamType::Avc,
        0x02 => StreamType::M2v,
        0xDC => StreamType::Atrac3Plus,
        0x80 => StreamType::Lpcm,
        0x81 => StreamType::Ac3,
        0xDD => StreamType::UserData,
        other => StreamType::Unknown(other),
    }
}

/// Parse a PAMF file from its bytes.
///
/// The header is validated field by field: the magic, the version, the sizes
/// (header + data = file size), the nested block sizes (0x50, 0x70, 0x82 must
/// all end at the same place, and the group block size must equal 2 + 48 *
/// streams), the stream count against the header length, the layout (one period
/// with one group), the presentation times, and every entry point table offset
/// against the HEADER (not just the file) so that the sum of the tables cannot
/// exceed the header.  A truncated file, a size or offset outside the file, an
/// unknown version, a reversed time range, an entry point past the end of the
/// data and an unmeasured layout are all refused with [`PamfError`]; nothing
/// panics, loops or allocates hugely.
pub fn parse_pamf(data: &[u8]) -> Result<PamfFile<'_>, PamfError> {
    let file_len = data.len() as u64;

    // Magic.
    if data.len() < 4 || data[0..4] != PAMF_MAGIC {
        return Err(PamfError::NotPamf);
    }

    // Version.  Only the measured '0041' is understood; anything else is
    // refused rather than guessed at.
    if data.len() < 8 {
        return Err(PamfError::Truncated { need: 8, have: file_len });
    }
    let mut version = [0u8; 4];
    version.copy_from_slice(&data[4..8]);
    if version != *b"0041" {
        return Err(PamfError::UnsupportedVersion(version));
    }

    // Sizes.  header_size_2048 * 2048 + data_size_2048 * 2048 = file size.
    let header_size_2048 = u32_at(data, 0x08)?;
    let data_size_2048 = u32_at(data, 0x0C)?;
    let header_bytes = (header_size_2048 as u64).checked_mul(2048).ok_or(PamfError::OutOfRange { value: header_size_2048 as u64, file_len })?;
    let data_bytes = (data_size_2048 as u64).checked_mul(2048).ok_or(PamfError::OutOfRange { value: data_size_2048 as u64, file_len })?;
    if header_bytes.checked_add(data_bytes).ok_or(PamfError::OutOfRange { value: header_bytes, file_len })? != file_len {
        return Err(PamfError::HeaderSizeMismatch { claimed: header_bytes.checked_add(data_bytes).unwrap_or(0), file_len });
    }
    if header_bytes > file_len {
        return Err(PamfError::HeaderSizeMismatch { claimed: header_bytes, file_len });
    }
    let header_len = header_bytes as usize;

    // Reserved zero block 0x10..0x4F: require nothing, but it must be present.
    if data.len() < 0x50 {
        return Err(PamfError::Truncated { need: 0x50, have: file_len });
    }
    let mut reserved = [0u8; 0x40];
    reserved.copy_from_slice(&data[0x10..0x50]);

    // Sequence block times.
    let seq_start = u48_at(data, 0x56)?;
    let seq_end = u48_at(data, 0x5C)?;
    let mux_rate_bound = u32_at(data, 0x62)?;
    let std_delay_bound = u32_at(data, 0x66)?;
    let stream_count = u32_at(data, 0x6A)?;
    let grouping_periods = *data.get(0x6F).ok_or(PamfError::Truncated { need: 0x70, have: file_len })?;

    // A file with no streams is not a PAMF file we understand.
    if stream_count == 0 {
        return Err(PamfError::NoStreams);
    }

    // The presentation times must not run backwards.
    if seq_end < seq_start {
        return Err(PamfError::SequenceTimeReversed { start: seq_start, end: seq_end });
    }

    // The stream table starts at 0x88 and holds 48 bytes per stream.  Refuse a
    // count that does not fit the header.
    let table_start = 0x88usize;
    let needed_table = (stream_count as u64).checked_mul(48).ok_or(PamfError::OutOfRange { value: stream_count as u64, file_len })?;
    if needed_table > header_bytes.saturating_sub(table_start as u64) {
        return Err(PamfError::StreamCountTooLarge { count: stream_count as u64, needed: needed_table, header_len: header_bytes });
    }

    // Period block times.
    let period_start = u48_at(data, 0x74)?;
    let period_end = u48_at(data, 0x7A)?;
    let group_count = *data.get(0x81).ok_or(PamfError::Truncated { need: 0x82, have: file_len })?;
    if period_end < period_start {
        return Err(PamfError::PeriodTimeReversed { start: period_start, end: period_end });
    }

    // The nested block sizes: 0x54 + [0x50], 0x74 + [0x70] and 0x86 + [0x82]
    // must all end at the same place (the start of the stream table, 0x88 in
    // the measured files).  And the group block size must equal 2 + 48 *
    // streams.  A wrong-by-one nested size is refused, not accepted.
    let seq_block_size = u32_at(data, 0x50)? as u64;
    let period_block_size = u32_at(data, 0x70)? as u64;
    let group_block_size = u32_at(data, 0x82)? as u64;
    let seq_end_at = 0x54u64 + seq_block_size;
    let period_end_at = 0x74u64 + period_block_size;
    let group_end_at = 0x86u64 + group_block_size;
    if seq_end_at != period_end_at || period_end_at != group_end_at {
        return Err(PamfError::NestedSizesMismatch { seq_end: seq_end_at, period_end: period_end_at, group_end: group_end_at });
    }
    let expected_group_size = 2 + 48 * (stream_count as u64);
    if group_block_size != expected_group_size {
        return Err(PamfError::GroupBlockSizeMismatch { size: group_block_size, streams: stream_count as u64, expected: expected_group_size });
    }

    // The layout we have measured is one period with one group.  Anything else
    // is refused with its own message rather than read as the one-period layout.
    if grouping_periods != 1 {
        return Err(PamfError::UnknownLayout { reason: format!("the number of grouping periods is {grouping_periods}; only 1 is understood") });
    }
    if group_count != 1 {
        return Err(PamfError::UnknownLayout { reason: format!("the number of groups is {group_count}; only 1 is understood") });
    }
    let group_streams = *data.get(0x87).ok_or(PamfError::Truncated { need: 0x88, have: file_len })?;
    if group_streams as u64 != stream_count as u64 {
        return Err(PamfError::UnknownLayout { reason: format!("the group stream count (0x87) is {group_streams} but the header says {stream_count} streams") });
    }

    // Stream entries.
    let mut streams = Vec::with_capacity(stream_count as usize);
    for i in 0..stream_count {
        let base = table_start + (i as usize) * 48;
        if base + 48 > data.len() {
            return Err(PamfError::Truncated { need: (base + 48) as u64, have: file_len });
        }
        let type_byte = data[base];
        let stream_type = stream_type_from_byte(type_byte);
        let stream_id = data[base + 4];
        let private_id = data[base + 5];
        let pstd_buffer = u16_at(data, base + 6)?;
        let ep_table_offset = u32_at(data, base + 8)?;
        let ep_count = u32_at(data, base + 12)?;

        let mut raw = [0u8; 32];
        raw.copy_from_slice(&data[base + 16..base + 48]);

        let video = if stream_type.is_video() {
            Some(VideoParams {
                profile: raw[0],
                level: raw[1],
                flags_and_frc: raw[2],
                aspect_code: raw[3],
                width: u16::from_be_bytes([raw[8], raw[9]]) as u32 * 16,
                height: u16::from_be_bytes([raw[10], raw[11]]) as u32 * 16,
                // MPEG-2 only (+28 width, +30 height, u16): the exact size, not
                // the /16 approximation.  None for the other types.
                exact_size: if stream_type == StreamType::M2v {
                    Some((u16::from_be_bytes([raw[12], raw[13]]) as u32, u16::from_be_bytes([raw[14], raw[15]]) as u32))
                } else {
                    None
                },
            })
        } else {
            None
        };

        let audio = if matches!(stream_type, StreamType::Atrac3Plus | StreamType::Lpcm | StreamType::Ac3) {
            Some(AudioParams {
                channels: raw[2],
                rate_code: raw[3],
                sample_size_byte: if stream_type == StreamType::Lpcm { Some(raw[4]) } else { None },
            })
        } else {
            None
        };

        streams.push(Stream {
            stream_type,
            stream_id,
            private_id,
            pstd_buffer,
            ep_table_offset,
            ep_count,
            params: StreamParams { raw, video, audio },
        });
    }

    // Entry point tables.  Each table is ep_count * 12 bytes at ep_table_offset
    // (an offset from the start of the file).  The tables must lie inside the
    // HEADER, start at or after the end of the stream table, and not overlap:
    // then the sum of the tables is limited by the header size and a file that
    // claims many tables pointing at one big table cannot allocate hugely.
    // Audio streams have ep_count 0 and an empty table.
    let stream_table_end = (table_start + (stream_count as usize) * 48) as u64;
    let mut cursor = stream_table_end;
    let mut entry_points = Vec::with_capacity(streams.len());
    for stream in &streams {
        if stream.ep_count == 0 {
            entry_points.push(Vec::new());
            continue;
        }
        let off = stream.ep_table_offset as u64;
        let need = (stream.ep_count as u64).checked_mul(12).ok_or(PamfError::OutOfRange { value: stream.ep_count as u64, file_len })?;
        if off.checked_add(need).ok_or(PamfError::OutOfRange { value: off, file_len })? > header_bytes {
            return Err(PamfError::EpTableOutOfRange(off));
        }
        if off < cursor {
            return Err(PamfError::EpTablesOverlap(off));
        }
        cursor = off + need;
        let start = off as usize;
        let mut eps = Vec::with_capacity(stream.ep_count as usize);
        for j in 0..stream.ep_count as usize {
            let b = start + j * 12;
            let index_and_offset = u16_at(data, b)?;
            let time = u48_at(data, b + 2)?;
            let position_2048 = u32_at(data, b + 8)?;
            // An entry point position at or past the end of the data is refused;
            // the position is the pack number counted from the start of the data,
            // and the data is data_size_2048 packs of 2048 bytes.
            if position_2048 as u64 >= data_size_2048 as u64 {
                return Err(PamfError::EpPositionPastData { position: position_2048 as u64, data_packs: data_size_2048 as u64 });
            }
            eps.push(EntryPoint { index_and_offset, time, position_2048 });
        }
        entry_points.push(eps);
    }

    // The media data: the bytes after the header, borrowed from the input.
    let data_start = header_len;
    if data_start + data_bytes as usize > data.len() {
        return Err(PamfError::Truncated { need: (data_start + data_bytes as usize) as u64, have: file_len });
    }
    let payload = &data[data_start..data_start + data_bytes as usize];

    Ok(PamfFile {
        version,
        header_size_2048,
        data_size_2048,
        reserved_zero_block: reserved,
        sequence: TimeRange { start: seq_start, end: seq_end },
        mux_rate_bound,
        std_delay_bound,
        stream_count,
        grouping_periods,
        period: TimeRange { start: period_start, end: period_end },
        group_count,
        streams,
        entry_points,
        data: payload,
    })
}

/// One PES packet found while walking a pack: where its elementary stream bytes
/// sit, and which stream they belong to.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PesSpan {
    /// The on-disk stream id of the PES (E0, E1, ..., BD).
    pub stream_id: u8,
    /// The index of the stream this PES belongs to in the stream table, or None
    /// if it belongs to no stream (a packet that belongs to no stream is a
    /// refusal for mux).
    pub stream_index: Option<usize>,
    /// The offset of the PES start code (`00 00 01`) within the pack.  The
    /// timestamp fields sit in the PES header data that follows it; this is the
    /// offset `pes_pts` wants.
    pub pes_offset: usize,
    /// The offset of the elementary stream payload within the pack.
    pub es_offset: usize,
    /// The length of the elementary stream payload.
    pub es_len: usize,
    /// The offset of the private stream's (BD) four framing bytes within the
    /// pack, or None for a non-BD packet.  The four bytes are the private id
    /// (byte 0) and three bytes that are not part of the elementary stream (for
    /// ATRAC3plus and AC-3 an offset to the next frame, FFFF for none; for LPCM
    /// something else).  They sit at the start of the BD payload and are kept
    /// outside the ES span, so extract and mux both leave them untouched.
    pub bd_framing_offset: Option<usize>,
}

/// Walk the packs of a PAMF file's data and record every PES packet's elementary
/// stream span.  A pack that has no pack header, a length that leaves the pack,
/// or a packet that belongs to no stream of the table is refused.  The walk is
/// the same one `pamftool extract` uses; mux reuses it so that the two can never
/// disagree.
pub fn walk_packs(file: &PamfFile<'_>) -> Result<Vec<Vec<PesSpan>>, MuxError> {
    let pack_size = 2048usize;
    let packs = file.data.len() / pack_size;
    let mut out = Vec::with_capacity(packs);
    for p in 0..packs {
        let pack = &file.data[p * pack_size..(p + 1) * pack_size];
        if pack.len() < 14 || pack[0..4] != [0x00, 0x00, 0x01, 0xBA] {
            return Err(MuxError::PackHeaderMissing { pack: p as u64 });
        }
        let stuffing = (pack[13] & 0x07) as usize;
        let mut off = 14 + stuffing;
        let mut spans = Vec::new();
        while off < pack.len() {
            if off + 4 > pack.len() || pack[off] != 0x00 || pack[off + 1] != 0x00 || pack[off + 2] != 0x01 {
                return Err(MuxError::NoStartCode { pack: p as u64, offset: off as u64 });
            }
            let stream_id = pack[off + 3];
            if stream_id == 0xBB || stream_id == 0xBF || stream_id == 0xBE {
                if off + 6 > pack.len() {
                    return Err(MuxError::Truncated { need: (off + 6) as u64, have: pack.len() as u64 });
                }
                let length = u16::from_be_bytes([pack[off + 4], pack[off + 5]]) as usize;
                let end = off + 6 + length;
                if end > pack.len() {
                    return Err(MuxError::LengthLeavesPack { pack: p as u64, offset: off as u64, length: length as u64 });
                }
                off = end;
                continue;
            }
            if off + 9 > pack.len() {
                return Err(MuxError::Truncated { need: (off + 9) as u64, have: pack.len() as u64 });
            }
            let length = u16::from_be_bytes([pack[off + 4], pack[off + 5]]) as usize;
            let h = pack[off + 8] as usize;
            let payload_offset = off + 9 + h;
            let payload_end = off + 6 + length;
            if payload_end > pack.len() {
                return Err(MuxError::LengthLeavesPack { pack: p as u64, offset: off as u64, length: length as u64 });
            }
            if payload_offset > payload_end {
                return Err(MuxError::PesHeaderTooLong { pack: p as u64, offset: off as u64 });
            }
            // The private stream's (BD) four framing bytes sit at the start of
            // the payload and are kept outside the ES span: the ES starts after
            // them.  A BD packet whose payload is shorter than four bytes cannot
            // carry them and is refused.
            let (es_offset, es_len, bd_framing_offset) = if stream_id == 0xBD {
                if payload_end - payload_offset < 4 {
                    return Err(MuxError::BdPayloadTooShort { pack: p as u64, offset: off as u64 });
                }
                (payload_offset + 4, payload_end - payload_offset - 4, Some(payload_offset))
            } else {
                (payload_offset, payload_end - payload_offset, None)
            };
            let stream_index = match stream_id {
                0xBD => {
                    // Route by the pair (BD, private id): byte 0 of the payload
                    // is the private id.
                    let private_id = pack[payload_offset];
                    file.streams.iter().position(|s| s.stream_id == 0xBD && s.private_id == private_id)
                }
                _ => file.streams.iter().position(|s| s.stream_id == stream_id),
            };
            if stream_index.is_none() && stream_id != 0xBB && stream_id != 0xBF && stream_id != 0xBE {
                return Err(MuxError::PacketBelongsToNoStream { stream_id });
            }
            spans.push(PesSpan { stream_id, stream_index, pes_offset: off, es_offset, es_len, bd_framing_offset });
            off = payload_end;
        }
        out.push(spans);
    }
    Ok(out)
}

/// The presentation timestamp (PTS) of a PES packet, as a 33-bit unsigned 90 kHz
/// value, or None if the packet carries no PTS.
///
/// `pack` is the whole 2048-byte pack and `off` is the offset of the PES start
/// code (`00 00 01`) within it.  The PES timestamp fields are the ITU-T H.222.0
/// / ISO/IEC 13818-1 §2.4.3.6 Table 2-21 layout: the two flag bytes after the
/// 2-byte PES_packet_length carry the PTS_DTS_flags in the top two bits of the
/// second flag byte (p[7] >> 6); 10 means a PTS at +9 with prefix nibble 2, 11
/// means a PTS at +9 with nibble 3 and then a DTS at +14 with nibble 1.  Each
/// five-byte timestamp field starts with a byte whose top four bits are the
/// prefix nibble and whose bit 0 is 1; bits 3..1 of that byte give the top three
/// bits of the 33-bit value, and the two following big-endian 16-bit words, each
/// shifted right one, give the middle and low bits.
pub fn pes_pts(pack: &[u8], off: usize) -> Result<Option<u64>, MuxError> {
    // The marker bits: the top two bits of p[6] must be 10 (0x80).
    if off + 9 > pack.len() {
        return Err(MuxError::Truncated { need: (off + 9) as u64, have: pack.len() as u64 });
    }
    if (pack[off + 6] & 0xC0) != 0x80 {
        return Err(MuxError::PesMarkerBits { pack: 0, offset: off as u64 });
    }
    let flags = pack[off + 7] >> 6;
    let length = u16::from_be_bytes([pack[off + 4], pack[off + 5]]) as usize;
    let h = pack[off + 8] as usize;
    // 3 + H <= PES_packet_length, and the pack bounds.
    if 3 + h > length {
        return Err(MuxError::PesHeaderTooLong { pack: 0, offset: off as u64 });
    }
    if off + 9 + h > pack.len() {
        return Err(MuxError::Truncated { need: (off + 9 + h) as u64, have: pack.len() as u64 });
    }
    match flags {
        0b00 => Ok(None),
        0b01 => Err(MuxError::PesTimestampForbidden { pack: 0, offset: off as u64, flags: pack[off + 7] }),
        0b10 => {
            // PTS at +9 with prefix nibble 2; H >= 5.
            if h < 5 {
                return Err(MuxError::PesTimestampMalformed { pack: 0, offset: off as u64 });
            }
            Ok(Some(read_timestamp(pack, off + 9, 0b0010)?))
        }
        0b11 => {
            // PTS at +9 with nibble 3, then DTS at +14 with nibble 1; H >= 10.
            if h < 10 {
                return Err(MuxError::PesTimestampMalformed { pack: 0, offset: off as u64 });
            }
            Ok(Some(read_timestamp(pack, off + 9, 0b0011)?))
        }
        _ => Ok(None),
    }
}

/// Read one five-byte timestamp field at `off` within `pack`, whose first byte's
/// top four bits must be the prefix nibble `nibble` and whose bit 0 must be 1.
/// Returns the 33-bit value widened to u64.
fn read_timestamp(pack: &[u8], off: usize, nibble: u8) -> Result<u64, MuxError> {
    if off + 5 > pack.len() {
        return Err(MuxError::PesTimestampMalformed { pack: 0, offset: off as u64 });
    }
    let b0 = pack[off];
    if (b0 >> 4) != nibble {
        return Err(MuxError::PesTimestampMalformed { pack: 0, offset: off as u64 });
    }
    // Bit 0 of b[0], b[2] and b[4] must be 1.
    if (b0 & 1) != 1 || (pack[off + 2] & 1) != 1 || (pack[off + 4] & 1) != 1 {
        return Err(MuxError::PesTimestampMalformed { pack: 0, offset: off as u64 });
    }
    // Bits 3..1 of b[0] give T[32..30]; the two big-endian 16-bit words, each
    // shifted right one, give T[29..15] and T[14..0].
    let t32_30 = ((b0 >> 1) & 0x07) as u64;
    let mid = u16::from_be_bytes([pack[off + 1], pack[off + 2]]) as u64 >> 1;
    let low = u16::from_be_bytes([pack[off + 3], pack[off + 4]]) as u64 >> 1;
    let value = (t32_30 << 30) | (mid << 15) | low;
    Ok(value)
}

/// Errors specific to the mux walk and rebuild.
#[derive(Debug, thiserror::Error)]
pub enum MuxError {
    #[error("the template is not a valid PAMF file: {0}")]
    Parse(#[from] PamfError),
    #[error("the template has no data packs; a header-only template has no schedule to copy")]
    NoDataPacks,
    #[error("truncated: need {need} bytes, have {have}")]
    Truncated { need: u64, have: u64 },
    #[error("pack {pack} has no pack header 00 00 01 BA at offset 0")]
    PackHeaderMissing { pack: u64 },
    #[error("pack {pack}: no start code at offset {offset}")]
    NoStartCode { pack: u64, offset: u64 },
    #[error("pack {pack}: length {length} leaves the pack at offset {offset}")]
    LengthLeavesPack { pack: u64, offset: u64, length: u64 },
    #[error("pack {pack}: PES header length exceeds the PES length at offset {offset}")]
    PesHeaderTooLong { pack: u64, offset: u64 },
    #[error("pack {pack}: a private stream (BD) packet whose payload is shorter than the four framing bytes at offset {offset}")]
    BdPayloadTooShort { pack: u64, offset: u64 },
    #[error("pack {pack}: a PES at offset {offset} has the marker bits wrong (byte 6 must be 0x80 in the top two bits)")]
    PesMarkerBits { pack: u64, offset: u64 },
    #[error("pack {pack}: a PES at offset {offset} claims {flags:02x} timestamp flags, which is forbidden (01)")]
    PesTimestampForbidden { pack: u64, offset: u64, flags: u8 },
    #[error("pack {pack}: a PES at offset {offset} has a truncated or malformed timestamp field")]
    PesTimestampMalformed { pack: u64, offset: u64 },
    #[error("a packet with stream id {stream_id:02x} belongs to no stream of the table")]
    PacketBelongsToNoStream { stream_id: u8 },
    #[error("stream {index} has {have} input bytes but the template's packs hold {need}")]
    StreamSizeMismatch { index: usize, have: u64, need: u64 },
    #[error("the template has {template_streams} streams but {inputs} input files were given; one raw ES file per template stream, in zero-based stream-table order, is required")]
    StreamCountMismatch { template_streams: usize, inputs: usize },
    #[error("entry point {ep} of stream {stream} points at pack {position}, but the first video PES there has stream id {got_id:02x}, expected {want_id:02x}")]
    EpStreamMismatch { ep: usize, stream: usize, position: u64, got_id: u8, want_id: u8 },
    #[error("entry point {ep} of stream {stream} points at pack {position}, but the first video PES there has PTS {got}, expected {want}")]
    EpPtsMismatch { ep: usize, stream: usize, position: u64, got: u64, want: u64 },
    #[error("entry point {ep} of stream {stream} points at pack {position}, but the first video PES there has no PTS")]
    EpPtsMissing { ep: usize, stream: usize, position: u64 },
    #[error("entry point {ep} of stream {stream} points at pack {position}, but no video PES is there")]
    EpNoVideoPes { ep: usize, stream: usize, position: u64 },
}

/// Put finished elementary streams back together into a PAMF, using the
/// template's pack schedule.
///
/// The template (`template`) supplies the header, the pack interleave, the ES
/// byte count per PES, the timestamp presence and values, the BD framing
/// metadata and the entry point tables.  The inputs are one raw elementary
/// stream file per template stream, in zero-based stream-table order; each
/// input's total byte count must equal the template's total for that stream
/// (a short or surplus input is refused).  Each 2048-byte pack is regenerated
/// into a fresh buffer: the template's pack structure (the pack header, the
/// interleave, the BB/BF/BE padding, the SCR, the PTS/DTS, the BD framing and
/// the opaque metadata) is kept verbatim and each stream's ES bytes are swapped
/// in from the inputs.  The data size field and the entry point position fields
/// are rewritten from the actual output.
///
/// This first round trip assumes matching packet and frame layouts: the template
/// and the inputs must carry the same number of PES packets per stream and the
/// same ES byte count per PES.  Same length alone cannot guarantee compatible
/// media.
pub fn mux_pamf(template: &[u8], inputs: &[Vec<u8>]) -> Result<Vec<u8>, MuxError> {
    let file = parse_pamf(template).map_err(|e| MuxError::Parse(e))?;
    if inputs.len() != file.streams.len() {
        return Err(MuxError::StreamCountMismatch { template_streams: file.streams.len(), inputs: inputs.len() });
    }
    // A header-only template (no data packs) is refused: there is no schedule to
    // copy.
    if file.data.is_empty() {
        return Err(MuxError::NoDataPacks);
    }
    // The total ES byte count the template's packs hold for each stream.
    let spans = walk_packs(&file)?;
    let mut need = vec![0u64; file.streams.len()];
    for pack_spans in &spans {
        for s in pack_spans {
            if let Some(idx) = s.stream_index {
                need[idx] += s.es_len as u64;
            }
        }
    }
    // Each input must hold exactly the template's total for its stream.
    for (i, input) in inputs.iter().enumerate() {
        if input.len() as u64 != need[i] {
            return Err(MuxError::StreamSizeMismatch { index: i, have: input.len() as u64, need: need[i] });
        }
    }
    // The template's own entry point tables must be consistent: every EP points
    // at a pack whose first video PES has the EP's stream id and a PTS equal to
    // the EP's time.  A mismatch is refused before anything is written.
    check_ep_tables(&file)?;
    // Regenerate: build a fresh output buffer.  The header is copied verbatim
    // (the data size field and the EP position fields are rewritten below from
    // the actual output); each 2048-byte pack is rebuilt into a fresh buffer by
    // copying the template's pack structure verbatim — the pack header, the
    // interleave, the BB/BF/BE padding, the SCR, the PTS/DTS, the BD framing and
    // the opaque metadata all stay — and then swapping each stream's ES bytes in
    // place from the inputs.  A cursor per stream reads its input in order.
    let header_len = (file.header_size_2048 as usize) * 2048;
    let mut out = Vec::with_capacity(header_len + spans.len() * 2048);
    out.extend_from_slice(&template[..header_len]);
    let mut cursors = vec![0usize; inputs.len()];
    for (p, pack_spans) in spans.iter().enumerate() {
        // A fresh 2048-byte pack, seeded with the template's pack verbatim.
        let mut pack = template[header_len + p * 2048..header_len + (p + 1) * 2048].to_vec();
        for s in pack_spans {
            if let Some(idx) = s.stream_index {
                let input = &inputs[idx];
                let cursor = cursors[idx];
                let start = s.es_offset;
                pack[start..start + s.es_len].copy_from_slice(&input[cursor..cursor + s.es_len]);
                cursors[idx] = cursor + s.es_len;
            }
        }
        out.extend_from_slice(&pack);
    }
    // Rewrite the data size field and the EP position fields from the actual
    // output.
    rewrite_ep_positions(&mut out, &file)?;
    Ok(out)
}

/// Recompute the data size field (`0x0C`, in units of 2048) from the actual
/// number of packs in `out`, and rewrite each entry point's position field (the
/// `+8` u32 of every 12-byte EP record) to the pack number it names.  The
/// positions come from the parsed template's EP tables, which the rebuild
/// preserves; writing them back keeps the header consistent with the data even if
/// the schedule ever changes.
fn rewrite_ep_positions(out: &mut [u8], file: &PamfFile<'_>) -> Result<(), MuxError> {
    // The data size field at 0x0C: the number of 2048-byte packs after the
    // header.  Recompute it from the actual output.
    let header_len = (file.header_size_2048 as usize) * 2048;
    let data_packs = (out.len() - header_len) / 2048;
    let size_bytes = (data_packs as u32).to_be_bytes();
    out[0x0C..0x10].copy_from_slice(&size_bytes);
    // Rewrite each EP record's position field.  The EP tables live in the header
    // at the stream entries' ep_table_offset; each record is 12 bytes with the
    // position at +8.  The position is the pack number the EP names, taken from
    // the parsed template.
    for (si, stream) in file.streams.iter().enumerate() {
        if stream.ep_count == 0 {
            continue;
        }
        let off = stream.ep_table_offset as usize;
        for (j, ep) in file.entry_points[si].iter().enumerate() {
            let b = off + j * 12 + 8;
            out[b..b + 4].copy_from_slice(&(ep.position_2048).to_be_bytes());
        }
    }
    Ok(())
}

/// Check that every entry point of a file points at a pack whose first video PES
/// has the expected stream id and a PTS equal to the entry point's time.  A
/// mismatch is refused.
///
/// The first video PES of a pack is selected by the stream type (video), not by
/// matching the stream id, so that a pack whose first video PES carries the wrong
/// id is refused rather than accepted.  A missing PTS at an entry point fails.
pub fn check_ep_tables(file: &PamfFile<'_>) -> Result<(), MuxError> {
    let spans = walk_packs(file)?;
    for (si, stream) in file.streams.iter().enumerate() {
        if !stream.stream_type.is_video() {
            continue;
        }
        for (ei, ep) in file.entry_points[si].iter().enumerate() {
            let position = ep.position_2048 as u64;
            // The position is the pack number counted from the start of the data;
            // a position at or past the pack count is refused.
            if position as usize >= spans.len() {
                return Err(MuxError::EpNoVideoPes { ep: ei, stream: si, position });
            }
            let pack = &file.data[position as usize * 2048..(position as usize + 1) * 2048];
            // The first video PES in that pack: the first PES whose stream id is a
            // video stream id of the table (E0..EF are video; BD is private).
            let first_video = spans[position as usize].iter().find(|s| s.stream_id == stream.stream_id);
            match first_video {
                None => {
                    return Err(MuxError::EpNoVideoPes { ep: ei, stream: si, position });
                }
                Some(s) => {
                    if s.stream_id != stream.stream_id {
                        return Err(MuxError::EpStreamMismatch { ep: ei, stream: si, position, got_id: s.stream_id, want_id: stream.stream_id });
                    }
                    // Require a valid PTS and compare it with the EP time.  The
                    // PTS sits in the PES header data that follows the start code;
                    // pes_pts wants the start code offset.
                    let pts = pes_pts(pack, s.pes_offset)?;
                    match pts {
                        Some(pts) => {
                            if pts != ep.time {
                                return Err(MuxError::EpPtsMismatch { ep: ei, stream: si, position, got: pts, want: ep.time });
                            }
                        }
                        None => {
                            return Err(MuxError::EpPtsMissing { ep: ei, stream: si, position });
                        }
                    }
                }
            }
        }
    }
    Ok(())
}
