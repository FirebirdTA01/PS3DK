//! `create`: a new PAMF from separate elementary streams, without a template.
//!
//! The first supported profile is one progressive H.264 stream and at most one
//! LPCM stream (48 kHz, 16 bit, stereo, big-endian).  Every header field, time
//! and pack position is computed from the streams and the options.  No stream
//! byte is changed: `extract` gives the inputs back.
//!
//! The container layout was measured from existing files (see the crate note and
//! docs/tools/pamftool.md); packs, PES packets and clocks are the public MPEG-2
//! systems standard (ISO/IEC 13818-1).

use crate::avc::{self, AvcError, AvcStream};
use crate::{check_ep_tables, parse_pamf, walk_packs, buffer, list, push, MuxError, NoMemory, PamfError, StreamType};

const PACK: usize = 2048;
/// The presentation starts at one second of the 90 kHz clock.
const START_90K: i64 = 90_000;
/// The clock of the first byte, 1/3 second, in units of 27 MHz.
const FIRST_SCR: i64 = 9_000_000;
/// No byte waits longer than this for its decoding time, 90 kHz.
const STD_DELAY: i64 = 90_000;
/// The pictures that one pack touches lie within this time, 90 kHz.  It keeps a
/// pack of many small pictures from being too early for one and too late for
/// another.
const PACK_SPAN: i64 = 22_500;
/// The limit of the video buffer, and the least size that is written, in KiB:
/// the largest and the smallest of the measured files.
const VIDEO_BUFFER_MAX_KIB: usize = 2360;
const VIDEO_BUFFER_MIN_KIB: usize = 285;
const LPCM_BUFFER_KIB: usize = 128;
/// The bytes of an LPCM unit: 5 ms of 48 kHz, 16 bit, stereo (240 frames).
pub const LPCM_UNIT: usize = 960;
const LPCM_UNIT_90K: i64 = 450;
const VIDEO_ID: u8 = 0xE0;
const LPCM_PRIVATE_ID: u8 = 0x40;

const PACK_HEADER: usize = 14;
const SYSTEM_HEADER: usize = 18;
/// A PES header without its optional fields.
const PES_HEADER: usize = 9;
/// Private stream 2 without its picture list: the packet header, then the id
/// bytes, four offsets, a zero word, the list size and the picture count.
const ENTRY_INFO: usize = 6 + 18;
/// The most pictures from one entry point to the next: their list must fit the
/// first pack beside a PES packet with at least one byte.
pub const MAX_ENTRY_PICTURES: usize = (PACK - PACK_HEADER - SYSTEM_HEADER - ENTRY_INFO - PES_HEADER - 13 - 1) / 4;

/// The rate `create` uses without `--mux-rate`, in units of 50 bytes per second:
/// 6,000,000 bytes per second.
pub const DEFAULT_MUX_RATE: u32 = 120_000;
/// The rate field has 22 bits.
pub const MAX_MUX_RATE: u32 = (1 << 22) - 1;

/// One of the frame rates that a PAMF can name.  The only values are those of
/// [`FRAME_RATES`]:
///
/// ```
/// let rate = pamftool::FRAME_RATES[0];
/// assert_eq!(rate.name(), "23.976");
/// ```
///
/// No other rate can be made:
///
/// ```compile_fail,E0451
/// let rate = pamftool::FrameRate { num: 0, ..pamftool::FRAME_RATES[0] };
/// ```
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct FrameRate {
    num: u32,
    den: u32,
    /// The frame rate code of the stream entry.
    code: u8,
    name: &'static str,
}

/// The frame rates of `cell/codec/pamf.h`, in the order of their codes.
pub const FRAME_RATES: [FrameRate; 7] = [
    FrameRate { num: 24000, den: 1001, code: 1, name: "23.976" },
    FrameRate { num: 24, den: 1, code: 2, name: "24" },
    FrameRate { num: 25, den: 1, code: 3, name: "25" },
    FrameRate { num: 30000, den: 1001, code: 4, name: "29.97" },
    FrameRate { num: 30, den: 1, code: 5, name: "30" },
    FrameRate { num: 50, den: 1, code: 6, name: "50" },
    FrameRate { num: 60000, den: 1001, code: 7, name: "59.94" },
];

impl FrameRate {
    /// The name, such as "29.97".
    pub fn name(self) -> &'static str {
        self.name
    }

    /// Find a rate by its name ("29.97") or as a fraction ("30000/1001").
    pub fn from_name(text: &str) -> Option<FrameRate> {
        FRAME_RATES.into_iter().find(|r| text == r.name || text == format!("{}/{}", r.num, r.den))
    }

    fn from_fraction(num: u64, den: u64) -> Option<FrameRate> {
        FRAME_RATES.into_iter().find(|r| num != 0 && num * u64::from(r.den) == den * u64::from(r.num))
    }

    /// The time of frame `n`, 90 kHz, rounded down as in the measured files.  It
    /// is always computed from the start, so the rounding never adds up.
    fn time(self, n: i64) -> i64 {
        (i128::from(n) * 90_000 * i128::from(self.den)).div_euclid(i128::from(self.num)) as i64
    }
}

/// The settings of [`create_pamf`].
#[derive(Debug, Clone, Copy)]
pub struct CreateOptions {
    /// The frame rate; needed when the video does not state a fixed one.
    pub frame_rate: Option<FrameRate>,
    /// The highest data rate, in units of 50 bytes per second.
    pub mux_rate: u32,
}

impl Default for CreateOptions {
    fn default() -> Self {
        CreateOptions { frame_rate: None, mux_rate: DEFAULT_MUX_RATE }
    }
}

/// Why a PAMF cannot be made.  Nothing has been written when one is returned.
#[derive(Debug, thiserror::Error)]
pub enum CreateError {
    #[error(transparent)]
    NoMemory(#[from] NoMemory),
    #[error("video: {0}")]
    Avc(#[from] AvcError),
    #[error("the video states no fixed frame rate; name it with --fps ({})", rate_names())]
    FrameRateNeeded,
    #[error("the video states a frame rate of {num}/{den}, which a PAMF cannot name (possible: {})", rate_names())]
    FrameRateUnsupported { num: u64, den: u64 },
    #[error("the video states a frame rate of {stream}, but --fps says {option}")]
    FrameRateConflict { stream: &'static str, option: &'static str },
    #[error("the mux rate {0} is out of range (1 to {MAX_MUX_RATE}, in units of 50 bytes per second)")]
    MuxRateOutOfRange(u32),
    #[error("the LPCM file is empty")]
    LpcmEmpty,
    #[error("the LPCM file has {0} bytes, not a multiple of {LPCM_UNIT} (5 ms of 48 kHz, 16 bit, stereo); add silence or cut it")]
    LpcmPartialUnit(usize),
    #[error("{0} pictures follow the entry point at picture {1} without another one (an IDR picture with its SPS and with every PPS used from there on); the most is {MAX_ENTRY_PICTURES} (use a shorter keyframe interval)")]
    EntryTooLong(usize, usize),
    #[error("picture {picture} has {size} bytes; the video buffer of {VIDEO_BUFFER_MAX_KIB} KiB cannot hold it")]
    PictureTooLarge { picture: usize, size: usize },
    #[error("the {stream} for {time:.3} s cannot arrive in time at a mux rate of {rate} ({} bytes per second); raise --mux-rate or lower the bit rate", u64::from(*rate) * 50)]
    RateTooLow { stream: &'static str, time: f64, rate: u32 },
    #[error("the reference pictures after the entry point at picture {0} reach past the 16 MiB that an entry point can describe")]
    ReferenceTooFar(usize),
    #[error("the streams are too long: {0}")]
    TooLong(&'static str),
    #[error("internal error: the new file does not read back ({0}); please report this")]
    ReadBack(String),
}

fn rate_names() -> String {
    FRAME_RATES.map(|r| r.name).join(", ")
}

/// One picture or LPCM unit as the buffer sees it: it ends at byte `end` of its
/// stream and leaves the buffer at `dts` (90 kHz).
#[derive(Debug, Clone, Copy)]
struct Unit {
    end: usize,
    pts: i64,
    dts: i64,
}

/// A stream on its way into the packs.
struct Feed {
    units: Vec<Unit>,
    buffer: usize,
    /// Bytes already in packs.
    sent: usize,
    /// The unit that holds the next byte.
    next: usize,
    /// The first unit still in the buffer.
    oldest: usize,
}

/// The part of a stream that goes into one pack.
#[derive(Debug, Clone, Copy)]
struct Chunk {
    start: usize,
    len: usize,
    /// The first and the last unit it touches.
    first: usize,
    last: usize,
    /// The first unit that starts in it.
    starts: Option<usize>,
    /// Whether the PES header names the buffer size.
    names_buffer: bool,
}

/// One pack of the finished schedule.
#[derive(Debug, Clone, Copy)]
struct Slot {
    is_video: bool,
    /// 27 MHz.
    scr: i64,
    chunk: Chunk,
    /// The entry point that starts here.
    entry: Option<usize>,
}

impl Feed {
    fn new(units: Vec<Unit>, buffer: usize) -> Self {
        Feed { units, buffer, sent: 0, next: 0, oldest: 0 }
    }

    fn start_of(&self, unit: usize) -> usize {
        if unit == 0 { 0 } else { self.units[unit - 1].end }
    }

    fn is_done(&self) -> bool {
        self.next == self.units.len()
    }

    /// Bytes in the buffer at `time` (27 MHz).
    fn level(&mut self, time: i64) -> usize {
        while self.oldest < self.next && self.units[self.oldest].dts * 300 <= time {
            self.oldest += 1;
        }
        self.sent - self.start_of(self.oldest)
    }

    /// The earliest time (27 MHz) at which the buffer takes `chunk`.  It always
    /// does when everything before the first unit of the chunk has left.
    fn earliest(&self, chunk: &Chunk) -> i64 {
        let mut time = (self.units[chunk.last].dts - STD_DELAY) * 300;
        let mut oldest = self.oldest;
        while self.sent + chunk.len - self.start_of(oldest) > self.buffer {
            assert!(oldest < chunk.first, "a chunk that the empty buffer cannot take");
            time = time.max(self.units[oldest].dts * 300);
            oldest += 1;
        }
        time
    }

    fn send(&mut self, chunk: &Chunk) {
        self.sent += chunk.len;
        self.next = chunk.last + usize::from(self.units[chunk.last].end == self.sent);
    }
}

/// An entry point: the picture, and the pictures up to the next one.
#[derive(Debug, Clone, Copy)]
struct Entry {
    picture: usize,
    count: usize,
}

/// The optional PES header fields of a chunk: how many bytes they take.
fn pes_fields(unit: Option<&Unit>, names_buffer: bool) -> usize {
    let times = match unit {
        None => 0,
        Some(u) if u.pts == u.dts => 5,
        Some(_) => 10,
    };
    times + if names_buffer { 3 } else { 0 }
}

/// The next video chunk.  An entry point always starts a pack.
fn video_chunk(feed: &Feed, entries: &[Entry], next_entry: usize) -> Chunk {
    let start = feed.sent;
    let first = feed.next;
    let entry = entries.get(next_entry).filter(|e| feed.start_of(e.picture) == start);
    // The pack ends before the next entry point and before a picture that is too
    // far in time.
    let following = entries.get(next_entry + usize::from(entry.is_some()));
    let mut limit_unit = following.map_or(feed.units.len(), |e| e.picture);
    if let Some(p) = (first + 1..limit_unit).take(PACK).find(|&p| feed.units[p].dts - feed.units[first].dts > PACK_SPAN) {
        limit_unit = p;
    }
    // It also ends where the buffer is full with nothing but this picture and what
    // follows: the picture must be complete before it can leave.
    let limit = feed.start_of(limit_unit).min(feed.start_of(first) + feed.buffer);
    let room = PACK - PACK_HEADER - PES_HEADER;
    let (starts, mut end) = if let Some(e) = entry {
        let used = SYSTEM_HEADER + ENTRY_INFO + 4 * e.count + pes_fields(Some(&feed.units[first]), true);
        (Some(first), start + room - used)
    } else {
        // The first picture that starts here, if the pack still reaches it with
        // its times in the header; otherwise the pack stops before it.
        let candidate = if feed.start_of(first) == start { first } else { first + 1 };
        let position = if candidate < limit_unit { feed.start_of(candidate) } else { limit };
        let with_times = start + room - feed.units.get(candidate).map_or(0, |u| pes_fields(Some(u), false));
        if candidate < limit_unit && position < with_times.min(limit) {
            (Some(candidate), with_times)
        } else {
            (None, (start + room).min(position))
        }
    };
    end = end.min(limit);
    let last = first + feed.units[first..].partition_point(|u| u.end < end);
    Chunk { start, len: end - start, first, last, starts, names_buffer: entry.is_some() }
}

/// The next LPCM chunk.
fn lpcm_chunk(feed: &Feed, names_buffer: bool) -> Chunk {
    let start = feed.sent;
    let first = feed.next;
    let candidate = start.div_ceil(LPCM_UNIT);
    let starts = (candidate < feed.units.len()).then_some(candidate);
    let room = PACK - PACK_HEADER - PES_HEADER - 4 - pes_fields(starts.map(|u| &feed.units[u]), names_buffer);
    let end = (start + room).min(feed.units[feed.units.len() - 1].end);
    Chunk { start, len: end - start, first, last: (end - 1) / LPCM_UNIT, starts, names_buffer }
}

/// Put both streams into packs.  Each pack goes to the stream whose data is
/// needed first.  Returns the packs and the most the video buffer ever held.
fn schedule(video: &mut Feed, mut audio: Option<&mut Feed>, entries: &[Entry], rate: u32) -> Result<(Vec<Slot>, usize), CreateError> {
    // Rounded up, so that the packs never exceed the stated rate.
    let bytes_per_second = i64::from(rate) * 50;
    let pack_time = (PACK as i64 * 27_000_000 + bytes_per_second - 1) / bytes_per_second;
    let mut slots = Vec::new();
    let mut time = FIRST_SCR + pack_time;
    let mut next_entry = 0;
    let mut audio_names_buffer = false;
    let mut peak = 0;
    loop {
        let mut best: Option<(bool, Chunk, i64)> = None; // is video, chunk, deadline
        let mut soonest = i64::MAX;
        if !video.is_done() {
            let chunk = video_chunk(video, entries, next_entry);
            let picture = chunk.first;
            let earliest = video.earliest(&chunk);
            soonest = earliest;
            if earliest <= time {
                best = Some((true, chunk, video.units[picture].dts));
            }
        }
        if let Some(audio) = audio.as_deref_mut().filter(|a| !a.is_done()) {
            let chunk = lpcm_chunk(audio, audio_names_buffer);
            let earliest = audio.earliest(&chunk);
            let deadline = audio.units[chunk.first].dts;
            soonest = soonest.min(earliest);
            if earliest <= time && best.as_ref().is_none_or(|b| deadline < b.2) {
                best = Some((false, chunk, deadline));
            }
        }
        let Some((is_video, chunk, deadline)) = best else {
            if soonest == i64::MAX {
                return Ok((slots, peak));
            }
            time = soonest;
            continue;
        };
        if time + pack_time > deadline * 300 {
            return Err(CreateError::RateTooLow {
                stream: if is_video { "video" } else { "LPCM" },
                time: (deadline - START_90K).max(0) as f64 / 90_000.0,
                rate,
            });
        }
        let mut entry = None;
        if is_video {
            if chunk.names_buffer {
                entry = Some(next_entry);
                next_entry += 1;
                audio_names_buffer = true;
            }
            video.send(&chunk);
            peak = peak.max(video.level(time));
        } else {
            audio_names_buffer = false;
            let audio = audio.as_deref_mut().expect("an LPCM chunk was chosen");
            audio.send(&chunk);
            audio.level(time);
        }
        push(&mut slots, Slot { is_video, scr: time, chunk, entry })?;
        time += pack_time;
    }
}

/// The entry points of a stream, whose first picture is always one.
fn entry_points(pictures: &[avc::Picture]) -> Result<Vec<Entry>, NoMemory> {
    let mut entries: Vec<Entry> = Vec::new();
    for (i, p) in pictures.iter().enumerate() {
        if p.is_entry {
            push(&mut entries, Entry { picture: i, count: 0 })?;
        }
        entries.last_mut().expect("the first picture is an entry point").count += 1;
    }
    Ok(entries)
}

/// What a video says about itself, read without making a PAMF.
#[derive(Debug, Clone, PartialEq)]
pub struct VideoFacts {
    /// `profile_idc`: 77 is Main, 100 is High.
    pub profile: u8,
    /// `level_idc`: ten times the level.
    pub level: u8,
    /// The coded width and height, whole macroblocks.
    pub coded_size: (u32, u32),
    /// The pixels that the frame crop cuts off: left, right, top, bottom.
    pub cut_off: [u32; 4],
    /// Width and height after the frame crop.
    pub shown_size: (u32, u32),
    /// The fixed frame rate that the video states, as a fraction.  A PAMF cannot
    /// name every one; see [`VideoFacts::frame_rate`].
    pub stated_rate: Option<(u64, u64)>,
    pub pictures: usize,
    pub entry_points: usize,
    /// The entry point with the most pictures up to the next one: its picture
    /// and that count.
    pub longest_entry: (usize, usize),
    /// The largest picture and its size in bytes.
    pub largest_picture: (usize, usize),
    /// The first picture that the buffer cannot hold, and its size.
    too_large: Option<(usize, usize)>,
    /// The first entry point with too many pictures, and their count.
    too_long: Option<(usize, usize)>,
}

impl VideoFacts {
    fn new(video: &AvcStream, entries: &[Entry]) -> VideoFacts {
        let sps = &video.sps;
        let coded_size = (16 * sps.width_mbs, 16 * sps.height_mbs);
        // The offsets count pairs of pixels (4:2:0, progressive).
        let cut_off = sps.crop.map(|pairs| 2 * pairs);
        let [left, right, top, bottom] = cut_off;
        let sizes = || video.pictures.iter().map(|p| p.size).enumerate();
        // The first one of the largest.
        let largest = |a: (usize, usize), b: (usize, usize)| if b.1 > a.1 { b } else { a };
        VideoFacts {
            profile: sps.profile,
            level: sps.level,
            coded_size,
            cut_off,
            // The parser has checked that the crop leaves a picture.
            shown_size: (coded_size.0 - left - right, coded_size.1 - top - bottom),
            // Two ticks per frame.  Without the fixed flag the numbers are only a
            // time base, so they say nothing about the rate.
            stated_rate: match sps.timing {
                Some((units, scale, true)) => Some((u64::from(scale), 2 * u64::from(units))),
                _ => None,
            },
            pictures: video.pictures.len(),
            entry_points: entries.len(),
            longest_entry: entries.iter().map(|e| (e.picture, e.count)).fold((0, 0), largest),
            largest_picture: sizes().fold((0, 0), largest),
            // This also keeps the size below the flag bits of a list word.
            too_large: sizes().find(|p| p.1 > VIDEO_BUFFER_MAX_KIB * 1024),
            too_long: entries.iter().find(|e| e.count > MAX_ENTRY_PICTURES).map(|e| (e.picture, e.count)),
        }
    }

    /// The frame rate of a PAMF from this video: the stated one or `option`.
    /// When there are both, they must agree.
    pub fn frame_rate(&self, option: Option<FrameRate>) -> Result<FrameRate, CreateError> {
        let stated = match self.stated_rate {
            Some((num, den)) => Some(FrameRate::from_fraction(num, den).ok_or(CreateError::FrameRateUnsupported { num, den })?),
            None => None,
        };
        match (stated, option) {
            (Some(s), Some(o)) if s != o => Err(CreateError::FrameRateConflict { stream: s.name, option: o.name }),
            (Some(r), _) | (None, Some(r)) => Ok(r),
            (None, None) => Err(CreateError::FrameRateNeeded),
        }
    }

    /// Whether every picture fits the buffer and every entry point its table.
    pub fn check_pictures(&self) -> Result<(), CreateError> {
        if let Some((picture, size)) = self.too_large {
            return Err(CreateError::PictureTooLarge { picture, size });
        }
        if let Some((picture, count)) = self.too_long {
            return Err(CreateError::EntryTooLong(count, picture));
        }
        Ok(())
    }
}

/// Read the facts of an H.264 byte stream.  An error means that no settings can
/// make a PAMF from it.  With facts, [`create_pamf`] can still refuse it: see
/// [`VideoFacts::frame_rate`] and [`VideoFacts::check_pictures`], which it uses
/// too; and the data must arrive in time at the mux rate.
pub fn video_facts(video: &[u8]) -> Result<VideoFacts, AvcError> {
    let avc = avc::parse_avc(video)?;
    Ok(VideoFacts::new(&avc, &entry_points(&avc.pictures)?))
}

/// Whether an LPCM stream has whole units.
pub fn check_lpcm(lpcm: &[u8]) -> Result<(), CreateError> {
    match lpcm.len() {
        0 => Err(CreateError::LpcmEmpty),
        n if n % LPCM_UNIT != 0 => Err(CreateError::LpcmPartialUnit(n)),
        _ => Ok(()),
    }
}

/// Make a PAMF from one H.264 byte stream and at most one raw LPCM stream.
///
/// The whole file is built and read back in memory; the caller writes it only
/// after this succeeds.
pub fn create_pamf(video: &[u8], lpcm: Option<&[u8]>, options: &CreateOptions) -> Result<Vec<u8>, CreateError> {
    if options.mux_rate == 0 || options.mux_rate > MAX_MUX_RATE {
        return Err(CreateError::MuxRateOutOfRange(options.mux_rate));
    }
    lpcm.map_or(Ok(()), check_lpcm)?;
    let avc = avc::parse_avc(video)?;
    let entries = entry_points(&avc.pictures)?;
    let facts = VideoFacts::new(&avc, &entries);
    let rate = facts.frame_rate(options.frame_rate)?;

    // A picture is decoded early enough for every picture to be shown on time;
    // at least one frame early, as in the measured files.
    let pictures = &avc.pictures;
    let delay = pictures.iter().enumerate().map(|(i, p)| i.saturating_sub(p.display)).max().unwrap_or(0).max(1) as i64;
    let units = list(pictures.iter().enumerate().map(|(i, p)| Unit {
        end: p.start + p.size,
        pts: START_90K + rate.time(p.display as i64),
        dts: START_90K + rate.time(i as i64 - delay),
    }))?;
    let mut end_time = START_90K + rate.time(pictures.len() as i64);
    let lpcm_unit = |i: usize| {
        let time = START_90K + i as i64 * LPCM_UNIT_90K;
        Unit { end: (i + 1) * LPCM_UNIT, pts: time, dts: time }
    };
    let lpcm_units = lpcm.map(|d| list((0..d.len() / LPCM_UNIT).map(lpcm_unit))).transpose()?;
    if let Some(u) = &lpcm_units {
        // An LPCM tail shorter than one unit does not lengthen the file, as in
        // the measured one.
        let lpcm_end = START_90K + u.len() as i64 * LPCM_UNIT_90K;
        if lpcm_end - end_time >= LPCM_UNIT_90K {
            end_time = lpcm_end;
        }
    }
    if end_time >= 1 << 33 {
        return Err(CreateError::TooLong("a time stamp has 33 bits, about 26 hours"));
    }

    facts.check_pictures()?;

    let mut video_feed = Feed::new(units, VIDEO_BUFFER_MAX_KIB * 1024);
    let mut lpcm_feed = lpcm_units.map(|u| Feed::new(u, LPCM_BUFFER_KIB * 1024));
    let (slots, peak) = schedule(&mut video_feed, lpcm_feed.as_mut(), &entries, options.mux_rate)?;
    if slots.len() > u32::MAX as usize {
        return Err(CreateError::TooLong("the data size does not fit its field"));
    }
    let video_buffer = 0x2000 | peak.div_ceil(1024).max(VIDEO_BUFFER_MIN_KIB) as u16;

    let offsets = reference_offsets(pictures, &entries, &slots, &video_feed)?;
    let mut out = header(&avc, rate, end_time, video_buffer, lpcm.is_some(), options.mux_rate, &entries, &offsets, &slots, &video_feed)?;
    let header_len = out.len();
    let data_len = slots.len() * PACK;
    out.try_reserve_exact(data_len).map_err(|_| NoMemory(data_len as u64))?;
    for slot in &slots {
        let info = slot.entry.map(|e| entry_info(pictures, &entries[e], &offsets[e]));
        let (feed, data, buffer) = if slot.is_video {
            (&video_feed, video, video_buffer)
        } else {
            (lpcm_feed.as_ref().expect("an LPCM pack"), lpcm.expect("an LPCM pack"), 0x2000 | LPCM_BUFFER_KIB as u16)
        };
        write_pack(&mut out, slot, feed, data, buffer, video_buffer, options.mux_rate, info.as_deref());
    }
    debug_assert_eq!(out.len(), header_len + slots.len() * PACK);
    read_back(&out, video, lpcm)?;
    Ok(out)
}

/// For every entry point the pack offsets of the ends of its first four
/// reference pictures, counted from the entry pack; fewer when there are fewer.
fn reference_offsets(pictures: &[avc::Picture], entries: &[Entry], slots: &[Slot], feed: &Feed) -> Result<Vec<Vec<u16>>, CreateError> {
    let mut packs: Vec<(usize, usize)> = buffer(slots.iter().filter(|s| s.is_video).count())?;
    packs.extend(slots.iter().enumerate().filter(|(_, s)| s.is_video).map(|(n, s)| (s.chunk.start, n)));
    // The pack that holds a byte of the video.
    let pack_of = |byte: usize| packs[packs.partition_point(|&(start, _)| start <= byte) - 1].1;
    let mut out = buffer(entries.len())?;
    for e in entries {
        let base = pack_of(feed.start_of(e.picture));
        let references = (e.picture..e.picture + e.count).filter(|&p| pictures[p].is_reference).take(4);
        let offsets = references.map(|p| {
            let offset = pack_of(feed.units[p].end - 1) - base;
            // The entry point record keeps 13 bits.
            u16::try_from(offset).ok().filter(|&o| o < 1 << 13).ok_or(CreateError::ReferenceTooFar(e.picture))
        });
        out.push(offsets.collect::<Result<Vec<u16>, _>>()?);
    }
    Ok(out)
}

/// The payload of private stream 2 at an entry point.
fn entry_info(pictures: &[avc::Picture], entry: &Entry, offsets: &[u16]) -> Vec<u8> {
    let mut v = vec![0x01, VIDEO_ID];
    for i in 0..4 {
        v.extend(offsets.get(i).copied().unwrap_or(0xFFFF).to_be_bytes());
    }
    v.extend([0; 4]);
    v.extend((2 + 4 * entry.count as u16).to_be_bytes());
    v.extend((entry.count as u16).to_be_bytes());
    for p in &pictures[entry.picture..entry.picture + entry.count] {
        let word = p.size as u32 | if p.is_reference { 1 << 23 } else { 0 };
        v.extend(word.to_be_bytes());
    }
    v
}

#[allow(clippy::too_many_arguments)]
fn header(
    avc: &AvcStream,
    rate: FrameRate,
    end_time: i64,
    video_buffer: u16,
    has_lpcm: bool,
    mux_rate: u32,
    entries: &[Entry],
    offsets: &[Vec<u16>],
    slots: &[Slot],
    feed: &Feed,
) -> Result<Vec<u8>, CreateError> {
    let streams = 1 + usize::from(has_lpcm);
    let table = 0x88 + 48 * streams;
    let len = (table + 12 * entries.len()).div_ceil(PACK) * PACK;
    if u32::try_from(len).is_err() {
        return Err(CreateError::TooLong("too many entry points"));
    }
    let mut h = buffer(len)?;
    h.resize(len, 0u8);
    let mut put = |at: usize, bytes: &[u8]| h[at..at + bytes.len()].copy_from_slice(bytes);
    let time = |t: i64| -> [u8; 6] { t.to_be_bytes()[2..].try_into().expect("six bytes") };
    let word = |v: usize| (v as u32).to_be_bytes();

    put(0x00, b"PAMF0041");
    put(0x08, &word(len / PACK));
    put(0x0C, &word(slots.len()));
    put(0x50, &word(table - 0x54));
    put(0x56, &time(START_90K));
    put(0x5C, &time(end_time));
    put(0x62, &mux_rate.to_be_bytes());
    put(0x66, &word(STD_DELAY as usize));
    put(0x6A, &word(streams));
    put(0x6F, &[1]);
    put(0x70, &word(table - 0x74));
    put(0x74, &time(START_90K));
    put(0x7A, &time(end_time));
    put(0x81, &[1]);
    put(0x82, &word(table - 0x86));
    put(0x87, &[streams as u8]);

    let sps = &avc.sps;
    let e = 0x88;
    put(e, &[StreamType::Avc.byte(), 0, 0, 0, VIDEO_ID, 0]);
    put(e + 6, &video_buffer.to_be_bytes());
    put(e + 8, &word(table));
    put(e + 12, &word(entries.len()));
    // Progressive (frameMbsOnlyFlag); the signal flag only with the fields.
    let flags = 0x80 | if sps.signal.is_some() { 0x40 } else { 0 } | rate.code;
    put(e + 16, &[sps.profile, sps.level, flags, sps.aspect_idc]);
    put(e + 20, &sps.sar.0.to_be_bytes());
    put(e + 22, &sps.sar.1.to_be_bytes());
    put(e + 24, &(sps.width_mbs as u16).to_be_bytes());
    put(e + 26, &(sps.height_mbs as u16).to_be_bytes());
    for (i, c) in sps.crop.iter().enumerate() {
        put(e + 28 + 2 * i, &(*c as u16).to_be_bytes());
    }
    if let Some(s) = sps.signal {
        let format = s.video_format << 5 | u8::from(s.full_range) << 4;
        put(e + 36, &[format, s.primaries, s.transfer, s.matrix]);
    }
    // Bit 7 entropy mode, bits 4-5 slices per picture.  The deblocking flag (bit
    // 6), nfwIdc (bits 0-1) and maxMeanBitrate (+41) are not understood yet and
    // stay 0.
    let slices = (avc.min_slices.min(4) - 1) as u8;
    put(e + 40, &[u8::from(avc.cabac) << 7 | slices << 4, 0]);

    if has_lpcm {
        let e = e + 48;
        put(e, &[StreamType::Lpcm.byte(), 0, 0, 0, 0xBD, LPCM_PRIVATE_ID]);
        put(e + 6, &(0x2000 | LPCM_BUFFER_KIB as u16).to_be_bytes());
        put(e + 18, &[2, 1, 0x40]); // stereo, 48 kHz, 16 bit
    }

    let positions = slots.iter().enumerate().filter_map(|(pack, s)| s.entry.map(|_| pack));
    for (i, ((entry, refs), pack)) in entries.iter().zip(offsets).zip(positions).enumerate() {
        let at = table + 12 * i;
        // An IDR picture is a reference picture, so there is at least one.
        let index = ((refs.len() - 1) as u16) << 14 | refs[refs.len() - 1];
        put(at, &index.to_be_bytes());
        put(at + 2, &time(feed.units[entry.picture].pts));
        put(at + 8, &word(pack));
    }
    Ok(h)
}

/// A PTS or DTS field with its four-bit prefix.
fn timestamp(prefix: u8, time: i64) -> [u8; 5] {
    let t = time as u64;
    let mid = (t >> 15 & 0x7FFF) as u16;
    let low = (t & 0x7FFF) as u16;
    let (m, l) = ((mid << 1 | 1).to_be_bytes(), (low << 1 | 1).to_be_bytes());
    [prefix << 4 | ((t >> 30 & 7) as u8) << 1 | 1, m[0], m[1], l[0], l[1]]
}

/// The MPEG-2 pack header.
fn pack_header(scr: i64, mux_rate: u32) -> [u8; PACK_HEADER] {
    let (base, ext) = ((scr / 300) as u64, (scr % 300) as u64);
    // 01, base 32-30, 1, base 29-15, 1, base 14-0, 1, extension, 1
    let bits = 0b01 << 46
        | (base >> 30 & 7) << 43
        | 1 << 42
        | (base >> 15 & 0x7FFF) << 27
        | 1 << 26
        | (base & 0x7FFF) << 11
        | 1 << 10
        | ext << 1
        | 1;
    let mut h = [0, 0, 1, 0xBA, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xF8];
    h[4..10].copy_from_slice(&bits.to_be_bytes()[2..]);
    h[10..13].copy_from_slice(&(mux_rate << 2 | 3).to_be_bytes()[1..]);
    h
}

/// Write one pack of 2048 bytes.
#[allow(clippy::too_many_arguments)]
fn write_pack(out: &mut Vec<u8>, slot: &Slot, feed: &Feed, data: &[u8], buffer: u16, video_buffer: u16, mux_rate: u32, info: Option<&[u8]>) {
    let end = out.len() + PACK;
    let chunk = &slot.chunk;
    out.extend(pack_header(slot.scr, mux_rate));
    if let Some(info) = info {
        out.extend([0, 0, 1, 0xBB, 0, 12]);
        out.extend(&(1u32 << 23 | mux_rate << 1 | 1).to_be_bytes()[1..]);
        // The stream bounds and flags of the measured files.
        out.extend([0x80, 0xF0, 0x7F]);
        out.push(0xB9);
        out.extend((0xC000 | video_buffer).to_be_bytes());
        out.extend([0xBD, 0xE7, 0x28]);
        out.extend([0, 0, 1, 0xBF]);
        out.extend((info.len() as u16).to_be_bytes());
        out.extend(info);
    }
    let unit = chunk.starts.map(|u| &feed.units[u]);
    let fields = pes_fields(unit, chunk.names_buffer);
    let framing = if slot.is_video { 0 } else { 4 };
    // A gap too small for a padding packet becomes stuffing in the PES header.
    let gap = end - out.len() - PES_HEADER - fields - framing - chunk.len;
    let stuffing = if gap < 8 { gap } else { 0 };
    out.extend([0, 0, 1, if slot.is_video { VIDEO_ID } else { 0xBD }]);
    out.extend(((3 + fields + stuffing + framing + chunk.len) as u16).to_be_bytes());
    let times = match unit {
        None => 0,
        Some(u) if u.pts == u.dts => 0x80,
        Some(_) => 0xC0,
    };
    out.extend([0x81, times | u8::from(chunk.names_buffer), (fields + stuffing) as u8]);
    match unit {
        None => {}
        Some(u) if u.pts == u.dts => out.extend(timestamp(2, u.pts)),
        Some(u) => {
            out.extend(timestamp(3, u.pts));
            out.extend(timestamp(1, u.dts));
        }
    }
    if chunk.names_buffer {
        out.push(0x1E);
        out.extend((0x4000 | buffer).to_be_bytes());
    }
    out.resize(out.len() + stuffing, 0xFF);
    if !slot.is_video {
        // The private id, the channel and rate codes, then the sample size code
        // (bits 14-15) with the distance to the next unit, all ones for none.
        let next = chunk.starts.map_or(0x3FFF, |u| (u * LPCM_UNIT - chunk.start) as u16);
        out.extend([LPCM_PRIVATE_ID, 0x31]);
        out.extend((0x4000 | next).to_be_bytes());
    }
    out.extend(&data[chunk.start..chunk.start + chunk.len]);
    if gap >= 8 {
        out.extend([0, 0, 1, 0xBE]);
        out.extend(((gap - 6) as u16).to_be_bytes());
        out.resize(end, 0xFF);
    }
    assert_eq!(out.len(), end, "a pack has {PACK} bytes");
}

/// Read the finished file with the same code as `extract` and compare.
/// Missing memory is no fault of the new file.
fn not_read(e: MuxError) -> CreateError {
    match e {
        MuxError::NoMemory(e) => e.into(),
        e => CreateError::ReadBack(e.to_string()),
    }
}

fn read_back(out: &[u8], video: &[u8], lpcm: Option<&[u8]>) -> Result<(), CreateError> {
    let fail = |e: &dyn std::fmt::Display| CreateError::ReadBack(e.to_string());
    let file = parse_pamf(out).map_err(|e| match e {
        PamfError::NoMemory(e) => e.into(),
        e => fail(&e),
    })?;
    check_ep_tables(&file).map_err(not_read)?;
    let mut rest = [video, lpcm.unwrap_or(&[])];
    for (p, spans) in walk_packs(&file).map_err(not_read)?.iter().enumerate() {
        for s in spans {
            let at = p * PACK + s.es_offset;
            let rest = &mut rest[s.stream_index.unwrap_or(0)];
            *rest = rest.strip_prefix(&file.data[at..at + s.es_len]).ok_or_else(|| fail(&"a stream differs"))?;
        }
    }
    if rest.iter().any(|r| !r.is_empty()) {
        return Err(fail(&"a stream is incomplete"));
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn missing_memory_is_no_internal_error() {
        assert!(matches!(not_read(MuxError::NoMemory(NoMemory(64))), CreateError::NoMemory(NoMemory(64))));
        assert!(matches!(not_read(MuxError::NoDataPacks), CreateError::ReadBack(_)));
    }
}
