//! Look into a PAMF and take streams out of it.

use std::path::{Path, PathBuf};

use pamftool::{extract_streams, list, parse_pamf, video_facts, AvcParams, NoMemory, PamfFile, Stream, StreamType, VideoParams, FRAME_RATES};

use crate::input::{still, Input};
use crate::task::Task;

/// One line about the file or a stream.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Fact {
    pub label: &'static str,
    pub value: String,
    /// Whether the meaning of the value is known.  If not, it is shown as it is in
    /// the file.
    pub known: bool,
}

/// Where a player can start.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Entry {
    /// Seconds since the start of the presentation.
    pub time: f64,
    /// Bytes from the start of the file.
    pub position: u64,
}

#[derive(Debug, Clone, PartialEq)]
pub struct StreamInfo {
    pub kind: &'static str,
    pub is_video: bool,
    /// The name that `pamftool extract` gives it.
    pub file_name: String,
    /// The bytes of the stream itself.
    pub size: u64,
    /// How the stream begins, to know files of its kind.
    pub head: Vec<u8>,
    pub facts: Vec<Fact>,
    pub entries: Vec<Entry>,
}

/// A PAMF that was read, with all its packs checked.
#[derive(Debug)]
pub struct Pamf {
    pub data: Vec<u8>,
    pub facts: Vec<Fact>,
    pub streams: Vec<StreamInfo>,
}

impl Pamf {
    /// Read a file, as long as it is `wanted`.
    pub fn read(data: Vec<u8>, wanted: &dyn Fn() -> bool) -> Result<Pamf, String> {
        let file = parse_pamf(&data).map_err(|e| e.to_string())?;
        still(wanted)?;
        let mut streams = Vec::new();
        for (i, stream) in extract_streams(&file).map_err(|e| e.to_string())?.into_iter().enumerate() {
            still(wanted)?;
            streams.push(stream_info(&file, i, &stream).map_err(|e| e.to_string())?);
        }
        let facts = file_facts(&file);
        Ok(Pamf { data, facts, streams })
    }

    /// The streams that are `chosen`, with their paths in `folder`.
    pub fn files(&self, chosen: &[bool], folder: &Path, wanted: &dyn Fn() -> bool) -> Result<Files, String> {
        let file = parse_pamf(&self.data).map_err(|e| e.to_string())?;
        still(wanted)?;
        let streams = extract_streams(&file).map_err(|e| e.to_string())?;
        let named = streams.into_iter().zip(&self.streams).zip(chosen).filter(|(_, &on)| on);
        Ok(named.map(|((data, info), _)| (folder.join(&info.file_name), data)).collect())
    }
}

pub(crate) fn known(label: &'static str, value: String) -> Fact {
    Fact { label, value, known: true }
}

fn seconds(time: u64) -> String {
    format!("{:.3} s", time as f64 / 90_000.0)
}

fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|b| format!("{b:02x}")).collect::<Vec<_>>().join(" ")
}

fn file_facts(file: &PamfFile) -> Vec<Fact> {
    let mut facts = vec![
        known("Version", String::from_utf8_lossy(&file.version).into_owned()),
        known("Header", format!("{} bytes", u64::from(file.header_size_2048) * 2048)),
        known("Data", format!("{} bytes", u64::from(file.data_size_2048) * 2048)),
        // The parser refuses an end before the start.
        known("Length", seconds(file.sequence.end - file.sequence.start)),
        known("Presentation", format!("{} to {}", seconds(file.sequence.start), seconds(file.sequence.end))),
        known("Highest data rate", format!("{} bytes per second", u64::from(file.mux_rate_bound) * 50)),
        known("Longest wait in a buffer", seconds(file.std_delay_bound.into())),
    ];
    if file.reserved_zero_block.iter().any(|&b| b != 0) {
        facts.push(Fact { label: "Bytes 0x10 to 0x4F", value: hex(&file.reserved_zero_block), known: false });
    }
    facts
}

fn stream_info(file: &PamfFile, index: usize, data: &[u8]) -> Result<StreamInfo, NoMemory> {
    let stream = &file.streams[index];
    let header = u64::from(file.header_size_2048) * 2048;
    let entry = |e: &pamftool::EntryPoint| Entry {
        time: (e.time as f64 - file.sequence.start as f64) / 90_000.0,
        position: header + u64::from(e.position_2048) * 2048,
    };
    Ok(StreamInfo {
        kind: stream.stream_type.name(),
        is_video: stream.stream_type.is_video(),
        file_name: stream.file_name(index),
        size: data.len() as u64,
        head: data[..data.len().min(64)].to_vec(),
        facts: stream_facts(stream, data),
        entries: list(file.entry_points[index].iter().map(entry))?,
    })
}

/// The size that is shown, and the coded one when a part of it is cut off.  `cut` is
/// in pixels: left, right, top, bottom.  A picture must be left.
pub fn size_facts(coded: (u32, u32), cut: [u32; 4]) -> Vec<Fact> {
    let [left, right, top, bottom] = cut;
    let mut facts = vec![known("Size", format!("{} x {}", coded.0 - left - right, coded.1 - top - bottom))];
    let sides = [(left, "left"), (right, "right"), (top, "above"), (bottom, "below")];
    let sides: Vec<_> = sides.iter().filter(|(n, _)| *n > 0).map(|(n, side)| format!("{n} {side}")).collect();
    if !sides.is_empty() {
        facts.push(known("Coded size", format!("{} x {}, cut off: {}", coded.0, coded.1, sides.join(", "))));
    }
    facts
}

/// The size of an H.264 stream.  The header has the cut as numbers without a unit;
/// the stream itself says how many pixels they are.  Without its word, a cut of 0
/// is not known to be right either.
fn avc_size(a: &AvcParams, data: &[u8]) -> Vec<Fact> {
    let coded = (a.width, a.height);
    let (left, right, top, bottom) = a.frame_crop;
    let same = |cut: &[u32; 4]| *cut == [left, right, top, bottom].map(|n| 2 * u32::from(n));
    match video_facts(data).ok().filter(|v| v.coded_size == coded && same(&v.cut_off)) {
        Some(v) => size_facts(coded, v.cut_off),
        None => vec![
            known("Coded size", format!("{} x {}", a.width, a.height)),
            Fact { label: "Frame crop", value: format!("left {left}, right {right}, top {top}, bottom {bottom}"), known: false },
        ],
    }
}

fn stream_facts(stream: &Stream, data: &[u8]) -> Vec<Fact> {
    let unit = if stream.pstd_buffer >> 13 & 1 == 1 { 1024 } else { 128 };
    let mut facts = vec![
        known("Stream id", format!("{:02x}, private {:02x}", stream.stream_id, stream.private_id)),
        known("Buffer", format!("{} bytes", u32::from(stream.pstd_buffer & 0x1FFF) * unit)),
    ];
    if let StreamType::Unknown(byte) = stream.stream_type {
        facts.insert(0, Fact { label: "Stream type", value: format!("{byte:02x}"), known: false });
    }
    match &stream.params.video {
        Some(VideoParams::Avc(a)) => {
            facts.extend(avc_size(a, data));
            facts.push(known("Profile and level", format!("{}, {}.{}", a.profile, a.level / 10, a.level % 10)));
            // The codes of AVC are those of the list, from 1 on.
            facts.push(match usize::from(a.frame_rate_code).checked_sub(1).and_then(|i| FRAME_RATES.get(i)) {
                Some(rate) => known("Pictures per second", rate.name().into()),
                None => Fact { label: "Frame rate code", value: a.frame_rate_code.to_string(), known: false },
            });
            facts.push(Fact { label: "Deblocking flag", value: a.deblocking_filter_flag.to_string(), known: false });
            facts.push(Fact { label: "nfwIdc", value: a.nfw_idc.to_string(), known: false });
            facts.push(Fact { label: "maxMeanBitrate", value: a.max_mean_bitrate.to_string(), known: false });
        }
        Some(VideoParams::M2v(m)) => {
            facts.push(known("Size", format!("{} x {}", m.exact_size.0, m.exact_size.1)));
            facts.push(Fact { label: "Profile and level", value: format!("{:02x}", m.profile_and_level), known: false });
            facts.push(Fact { label: "Frame rate code", value: m.frame_rate_code.to_string(), known: false });
        }
        None => {}
    }
    if let Some(a) = &stream.params.audio {
        facts.push(known("Channels", a.channels.to_string()));
        facts.push(match a.rate_code {
            1 => known("Sample rate", "48000 Hz".into()),
            code => Fact { label: "Sample rate code", value: code.to_string(), known: false },
        });
        match a.sample_size_byte {
            Some(0x40) => facts.push(known("Sample size", "16 bit".into())),
            Some(byte) => facts.push(Fact { label: "Sample size byte", value: format!("{byte:02x}"), known: false }),
            None => {}
        }
    }
    facts.push(Fact { label: "All parameter bytes", value: hex(&stream.params.raw), known: false });
    facts
}

/// The files of an extraction, ready to be written.
pub type Files = Vec<(PathBuf, Vec<u8>)>;

/// The opened PAMF and the streams that are chosen in it.
#[derive(Default)]
pub struct Inspect {
    pamf: Input<Pamf>,
    chosen: Vec<bool>,
    task: Task<Result<Files, String>>,
    failed: Option<String>,
    files: Option<Files>,
}

impl Inspect {
    pub fn pamf(&self) -> &Input<Pamf> {
        &self.pamf
    }

    /// Whether `output` is the opened file, see [`Input::is_at`].
    pub fn is_input(&self, output: &Path) -> bool {
        self.pamf.is_at(output)
    }

    fn changed(&mut self) {
        self.task.forget();
        self.failed = None;
        self.files = None;
    }

    pub fn close(&mut self) {
        self.changed();
        self.chosen.clear();
        self.pamf.clear();
    }

    pub fn open(&mut self, path: PathBuf) {
        self.changed();
        self.chosen.clear();
        self.pamf.choose(path, Pamf::read);
    }

    /// All streams are chosen in a file that was just opened.
    pub fn is_chosen(&self, stream: usize) -> bool {
        self.chosen.get(stream).copied().unwrap_or(false)
    }

    pub fn choose(&mut self, stream: usize, on: bool) {
        if self.is_chosen(stream) != on && stream < self.chosen.len() {
            self.changed();
            self.chosen[stream] = on;
        }
    }

    pub fn is_ready(&self) -> bool {
        self.pamf.ready().is_some() && self.chosen.contains(&true) && !self.task.is_running()
    }

    /// The files that [`Self::extract`] makes, to ask before any of them is written.
    pub fn outputs(&self, folder: &Path) -> Vec<PathBuf> {
        let streams = self.pamf.ready().map_or(&[][..], |pamf| &pamf.streams);
        streams.iter().enumerate().filter(|(i, _)| self.is_chosen(*i)).map(|(_, s)| folder.join(&s.file_name)).collect()
    }

    /// Take the chosen streams out, in memory.  Each keeps the name that it has when
    /// all are extracted.  Nothing is written.
    pub fn extract(&mut self, folder: &Path) {
        let Some(pamf) = self.pamf.ready().cloned().filter(|_| self.is_ready()) else { return };
        self.changed();
        let (chosen, folder) = (self.chosen.clone(), folder.to_owned());
        self.task.start(move |wanted| pamf.files(&chosen, &folder, wanted));
    }

    /// The finished files, once, for writing.
    pub fn take_files(&mut self) -> Option<Files> {
        self.files.take()
    }

    pub fn failure(&self) -> Option<&str> {
        self.failed.as_deref()
    }

    /// Take what the background work has finished.  Call it in every frame.
    pub fn poll(&mut self) {
        if self.pamf.poll() {
            self.chosen = vec![true; self.pamf.ready().map_or(0, |pamf| pamf.streams.len())];
        }
        match self.task.poll() {
            None => {}
            Some(Some(Ok(files))) => self.files = Some(files),
            Some(Some(Err(e))) => self.failed = Some(e),
            Some(None) => self.failed = Some("taking the streams out has stopped".into()),
        }
    }

    pub fn is_busy(&self) -> bool {
        self.pamf.is_reading() || self.task.is_running()
    }
}
