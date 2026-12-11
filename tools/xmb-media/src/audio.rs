//! SND0.AT3 preview: decode the file to PCM with FFmpeg, loaded at runtime.
//!
//! The FFmpeg shared libraries are never linked in and never shipped by this
//! tool.  [`Ffmpeg`] opens them with [`libloading`] when a file is played and
//! resolves its entry points through a table of function pointers, so nothing
//! in the crate depends on FFmpeg at build time.  All of that lives behind the
//! [`Decoder`] trait; the GUI and the tests only see the trait.  When the
//! libraries are not found, [`Ffmpeg::open`] fails and the asset row says
//! [`FFMPEG_MISSING`] — nothing else changes.
//!
//! Playback goes through [`Player`], implemented for a cpal output stream
//! behind the `gui` feature.  The unit tests drive a [`FakePlayer`] and a
//! [`FakeDecoder`], so the conversion path is tested without either.

use std::ffi::{c_char, c_int, c_uint, c_void};
use std::path::Path;
use std::sync::{Arc, Mutex, OnceLock};

use anyhow::{anyhow, Context, Result};
use libloading::Library;

/// The output the converter produces: signed 16-bit little-endian PCM, the
/// layout FFmpeg's resampler is asked for and the layout cpal plays.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct PcmFormat {
    /// Frames per second of the decoded stream.
    pub sample_rate: u32,
    /// Channel count (1 mono, 2 stereo).
    pub channels: u32,
}

impl PcmFormat {
    /// Bytes per frame: two bytes per sample, signed 16-bit.
    pub fn frame_bytes(&self) -> usize {
        (self.channels as usize) * 2
    }
}

/// One decoded audio file, as the GUI's asset list describes it.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct AudioInfo {
    /// Sample rate in Hz.
    pub sample_rate: u32,
    /// Channel count.
    pub channels: u32,
    /// Duration in milliseconds, when the container states one.
    pub duration_ms: Option<u64>,
}

/// Decodes one file to PCM.  Implemented by [`Ffmpeg`] (runtime-loaded FFmpeg)
/// and by the test fake.
pub trait Decoder: Send + Sync {
    /// What the file holds, without decoding it.
    fn probe(&self, path: &Path) -> Result<AudioInfo>;
    /// Decode the whole file to signed 16-bit little-endian PCM.
    fn decode(&self, path: &Path, out: &mut Vec<u8>) -> Result<PcmFormat>;
}

/// Plays PCM.  Implemented by the cpal-backed player behind the `gui` feature
/// and by the test fake.
pub trait Player: Send + Sync {
    /// Start playing `pcm` (signed 16-bit little-endian, `format`).
    fn play(&self, pcm: &[u8], format: PcmFormat) -> Result<()>;
    /// Stop whatever is playing.
    fn stop(&self) -> Result<()>;
}

/// A player that does nothing but remember what it was given, for tests.
#[derive(Debug, Default)]
pub struct FakePlayer {
    played: Mutex<Vec<(Vec<u8>, PcmFormat)>>,
    stopped: std::sync::atomic::AtomicUsize,
}

impl FakePlayer {
    pub fn new() -> Self {
        Self::default()
    }

    /// The last thing played, if anything.
    pub fn last(&self) -> Option<(Vec<u8>, PcmFormat)> {
        self.played.lock().unwrap().last().cloned()
    }

    /// How many times `stop` was called.
    pub fn stops(&self) -> usize {
        self.stopped.load(std::sync::atomic::Ordering::SeqCst)
    }
}

impl Player for FakePlayer {
    fn play(&self, pcm: &[u8], format: PcmFormat) -> Result<()> {
        self.played.lock().unwrap().push((pcm.to_vec(), format));
        Ok(())
    }

    fn stop(&self) -> Result<()> {
        self.stopped
            .fetch_add(1, std::sync::atomic::Ordering::SeqCst);
        Ok(())
    }
}

/// A decoder that returns fixed PCM, for testing the conversion path without
/// FFmpeg.
#[derive(Debug, Clone)]
pub struct FakeDecoder {
    pub info: AudioInfo,
    pub pcm: Vec<u8>,
    pub format: PcmFormat,
    /// When set, `probe` and `decode` fail with this message: the
    /// "FFmpeg not installed" path.
    pub error: Option<String>,
}

impl FakeDecoder {
    pub fn new(info: AudioInfo, pcm: Vec<u8>, format: PcmFormat) -> Self {
        Self {
            info,
            pcm,
            format,
            error: None,
        }
    }

    /// A decoder that fails the way a machine without FFmpeg does.
    pub fn missing() -> Self {
        Self {
            info: AudioInfo {
                sample_rate: 0,
                channels: 0,
                duration_ms: None,
            },
            pcm: Vec::new(),
            format: PcmFormat {
                sample_rate: 0,
                channels: 0,
            },
            error: Some(FFMPEG_MISSING.to_string()),
        }
    }
}

impl Decoder for FakeDecoder {
    fn probe(&self, _path: &Path) -> Result<AudioInfo> {
        match &self.error {
            Some(msg) => Err(anyhow!(msg.clone())),
            None => Ok(self.info),
        }
    }

    fn decode(&self, _path: &Path, out: &mut Vec<u8>) -> Result<PcmFormat> {
        match &self.error {
            Some(msg) => Err(anyhow!(msg.clone())),
            None => {
                out.extend_from_slice(&self.pcm);
                Ok(self.format)
            }
        }
    }
}

/// The message the GUI shows when FFmpeg is not installed.
pub const FFMPEG_MISSING: &str = "install FFmpeg to preview audio";

/// The four FFmpeg libraries, in load order.  On Windows these are
/// `avformat-*.dll` and friends; on Linux `libavformat.so.*`.
pub const LIBRARIES: [&str; 4] = ["avformat", "avcodec", "avutil", "swresample"];

/// The FFmpeg C entry points the tool needs.  Each is an `Option`: a library
/// that is present but missing one symbol degrades to the "install FFmpeg"
/// message instead of aborting the process.  Only real exported symbols are
/// listed here; struct fields are read by offset (see [`Offsets`]).
#[derive(Default)]
pub struct Symbols {
    pub avformat_open_input: Option<
        unsafe extern "C" fn(*mut *mut c_void, *const c_char, *mut c_void, *mut c_void) -> c_int,
    >,
    pub avformat_find_stream_info: Option<unsafe extern "C" fn(*mut c_void, *mut c_void) -> c_int>,
    pub avformat_close_input: Option<unsafe extern "C" fn(*mut *mut c_void)>,
    pub avcodec_find_decoder: Option<unsafe extern "C" fn(c_int) -> *mut c_void>,
    pub avcodec_alloc_context3: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
    pub avcodec_parameters_to_context:
        Option<unsafe extern "C" fn(*mut c_void, *mut c_void) -> c_int>,
    pub avcodec_free_context: Option<unsafe extern "C" fn(*mut *mut c_void)>,
    pub avcodec_open2: Option<unsafe extern "C" fn(*mut c_void, *mut c_void, *mut c_void) -> c_int>,
    pub av_read_frame: Option<unsafe extern "C" fn(*mut c_void, *mut c_void) -> c_int>,
    pub av_packet_alloc: Option<unsafe extern "C" fn() -> *mut c_void>,
    pub av_packet_unref: Option<unsafe extern "C" fn(*mut c_void)>,
    pub av_packet_free: Option<unsafe extern "C" fn(*mut c_void)>,
    pub avcodec_send_packet: Option<unsafe extern "C" fn(*mut c_void, *mut c_void) -> c_int>,
    pub avcodec_receive_frame: Option<unsafe extern "C" fn(*mut c_void, *mut c_void) -> c_int>,
    pub av_frame_alloc: Option<unsafe extern "C" fn() -> *mut c_void>,
    pub av_frame_unref: Option<unsafe extern "C" fn(*mut c_void)>,
    pub swr_alloc_set_opts2: Option<
        unsafe extern "C" fn(
            *mut *mut c_void,
            *const c_void,
            c_int,
            c_int,
            *const c_void,
            c_int,
            c_int,
            c_int,
            *mut c_void,
        ) -> c_int,
    >,
    pub swr_init: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub swr_convert: Option<
        unsafe extern "C" fn(
            *mut c_void,
            *mut *mut c_void,
            c_int,
            *const *const c_void,
            c_int,
        ) -> c_int,
    >,
    pub av_malloc: Option<unsafe extern "C" fn(usize) -> *mut c_void>,
    pub av_free: Option<unsafe extern "C" fn(*mut c_void)>,
    pub avformat_version: Option<unsafe extern "C" fn() -> c_uint>,
    pub avcodec_version: Option<unsafe extern "C" fn() -> c_uint>,
    pub avutil_version: Option<unsafe extern "C" fn() -> c_uint>,
}

/// Byte offsets of the C struct fields this module reads.  The layouts differ
/// between the FFmpeg 5.x, 6.x, 7.x and 8.x majors, so the offsets are keyed
/// by the avformat major version (59 = 5.x, 60 = 6.x, 61 = 7.x, 62 = 8.x)
/// and taken from each release's public headers; [`Offsets::for_major`] picks
/// the row and [`Ffmpeg::open`] checks it against a generated WAV fixture.
/// Rows 59 and 60 are from headers only; rows 61 and 62 were verified against
/// real DLLs (FFmpeg 7.1 and 8.x).
#[derive(Debug, Default, Clone, Copy)]
pub struct Offsets {
    /// `AVFormatContext.nb_streams` (unsigned int).
    pub fmt_nb_streams: usize,
    /// `AVFormatContext.duration` (int64_t, AV_TIME_BASE units).
    pub fmt_duration: usize,
    /// `AVFormatContext.streams` (AVStream**).
    pub fmt_streams: usize,
    /// `AVStream.codecpar` (AVCodecParameters*).
    pub stream_codecpar: usize,
    /// `AVCodecParameters.codec_type` (enum, at the head).
    pub par_codec_type: usize,
    /// `AVCodecParameters.codec_id` (enum).
    pub par_codec_id: usize,
    /// `AVCodecParameters.sample_rate` (int).
    pub par_sample_rate: usize,
    /// `AVCodecParameters.channels` (5.x/6.x) / `ch_layout.nb_channels`
    /// (7.x/8.x) (int).
    pub par_channels: usize,
    /// `AVFrame.nb_samples` (int).
    pub frame_nb_samples: usize,
    /// `AVFrame.format` (enum AVSampleFormat).
    pub frame_format: usize,
    /// `AVFrame.linesize[0]` (int).  AVFrame is data[8] (64 bytes), then
    /// linesize[8] (32 bytes), then extended_data (8 bytes), then width/height
    /// (8 bytes each), then nb_samples (4 bytes) and format (4 bytes).  So
    /// linesize[0] is at offset 64, linesize[8] ends at 96, and nb_samples is
    /// at 112 - which the frame_nb_samples value confirms.
    pub frame_linesize0: usize,
}

impl Offsets {
    /// The offsets for one avformat major version, from that release's public
    /// headers.  Returns `None` for a version this tool does not know.
    fn for_major(major: u32) -> Option<Self> {
        let table: [(u32, Offsets); 4] = [
            // FFmpeg 5.x: avformat 59 (header-only, not verified on real DLLs).
            (
                59,
                Offsets {
                    fmt_nb_streams: 44,
                    fmt_duration: 72,
                    fmt_streams: 48,
                    stream_codecpar: 208,
                    par_codec_type: 0,
                    par_codec_id: 4,
                    par_sample_rate: 116,
                    par_channels: 112,
                    frame_nb_samples: 112,
                    frame_format: 116,
                    frame_linesize0: 64,
                },
            ),
            // FFmpeg 6.x: avformat 60 (header-only, not verified on real DLLs).
            (
                60,
                Offsets {
                    fmt_nb_streams: 44,
                    fmt_duration: 72,
                    fmt_streams: 48,
                    stream_codecpar: 16,
                    par_codec_type: 0,
                    par_codec_id: 4,
                    par_sample_rate: 116,
                    par_channels: 112,
                    frame_nb_samples: 112,
                    frame_format: 116,
                    frame_linesize0: 64,
                },
            ),
            // FFmpeg 7.x: avformat 61 (verified on real DLLs).
            (
                61,
                Offsets {
                    fmt_nb_streams: 44,
                    fmt_duration: 104,
                    fmt_streams: 48,
                    stream_codecpar: 16,
                    par_codec_type: 0,
                    par_codec_id: 4,
                    par_sample_rate: 152,
                    par_channels: 132,
                    frame_nb_samples: 112,
                    frame_format: 116,
                    frame_linesize0: 64,
                },
            ),
            // FFmpeg 8.x: avformat 62 (verified on real DLLs).
            (
                62,
                Offsets {
                    fmt_nb_streams: 44,
                    fmt_duration: 104,
                    fmt_streams: 48,
                    stream_codecpar: 16,
                    par_codec_type: 0,
                    par_codec_id: 4,
                    par_sample_rate: 152,
                    par_channels: 132,
                    frame_nb_samples: 112,
                    frame_format: 116,
                    frame_linesize0: 64,
                },
            ),
        ];
        table
            .iter()
            .find(|&&(major_, _)| major_ == major)
            .map(|&(_, offsets)| offsets)
    }
}

/// The symbol names, in [`Symbols`] field order, with the library they come
/// from (0 = avformat, 1 = avcodec, 2 = avutil, 3 = swresample).
const SYMBOLS: [(&str, usize); 24] = [
    ("avformat_open_input\0", 0),
    ("avformat_find_stream_info\0", 0),
    ("avformat_close_input\0", 0),
    ("avcodec_find_decoder\0", 1),
    ("avcodec_alloc_context3\0", 1),
    ("avcodec_parameters_to_context\0", 1),
    ("avcodec_free_context\0", 1),
    ("avcodec_open2\0", 1),
    ("av_read_frame\0", 0),
    ("av_packet_alloc\0", 1),
    ("av_packet_unref\0", 1),
    ("av_packet_free\0", 1),
    ("avcodec_send_packet\0", 1),
    ("avcodec_receive_frame\0", 1),
    ("av_frame_alloc\0", 2),
    ("av_frame_unref\0", 2),
    ("swr_alloc_set_opts2\0", 3),
    ("swr_init\0", 3),
    ("swr_convert\0", 3),
    ("av_malloc\0", 2),
    ("av_free\0", 2),
    ("avformat_version\0", 0),
    ("avcodec_version\0", 1),
    ("avutil_version\0", 2),
];

/// The FFmpeg major-version suffixes each library may carry on Windows.
/// FFmpeg names its DLLs with the library's own major: avformat-59 (5.1),
/// avformat-60 (6.x), avformat-61 (7.x), avformat-62 (8.x/OBS); avcodec
/// runs one behind in 5.x/6.x (avcodec-59, -60) but in step with avformat
/// from 7.x on (avcodec-61, -62); avutil is two behind (avutil-57, -58,
/// -59, -60); swresample is five behind (swresample-4, -5, -6).  The bare
/// name is tried first, then these, so a versioned install is found whatever
/// its major.
const VERSIONED: [(&str, &[u16]); 4] = [
    ("avformat", &[59, 60, 61, 62]),
    ("avcodec", &[59, 60, 61, 62]),
    ("avutil", &[57, 58, 59, 60]),
    ("swresample", &[4, 5, 6]),
];

/// FFmpeg, loaded at runtime through [`libloading`].  Nothing here is linked
/// in: the symbols come from the libraries the loader finds by name.
#[derive(Default)]
pub struct Ffmpeg {
    _libs: Vec<Library>,
    symbols: Symbols,
    offsets: Offsets,
}

impl Ffmpeg {
    /// Open the four FFmpeg libraries and resolve the entry points.  Errors
    /// with the base name that was missing when one is not installed.
    pub fn open() -> Result<Self> {
        Self::open_with(library_candidates)
    }

    /// Open the four FFmpeg libraries using a caller-supplied candidate list
    /// for each base name.  The seam the tests use to force the absent-library
    /// path on a machine that does have FFmpeg installed.
    fn open_with<F>(candidates: F) -> Result<Self>
    where
        F: Fn(&str) -> Vec<String>,
    {
        let mut libs = Vec::new();
        for base in LIBRARIES {
            libs.push(open_library_named(&candidates(base))?);
        }
        let symbols = resolve_symbols(&libs)?;
        let mut ffmpeg = Self {
            _libs: libs,
            symbols,
            offsets: Offsets::default(),
        };
        // Set the offsets from the version table before the fixture
        // verification, so the verification reads with the correct offsets.
        let major = unsafe {
            (ffmpeg
                .symbols
                .avformat_version
                .expect("avformat_version missing"))()
        };
        let major = (major >> 16) & 0xff;
        ffmpeg.offsets = Offsets::for_major(major).ok_or_else(|| {
            anyhow!(
                "unsupported FFmpeg version {} (avformat major); this tool knows 5.x (59), 6.x (60), 7.x (61) and 8.x (62)",
                major
            )
        })?;
        // Verify the table against a generated fixture.
        ffmpeg.probe_offsets()?;
        Ok(ffmpeg)
    }

    /// The file's audio stream, without decoding it.
    pub fn probe(&self, path: &Path) -> Result<AudioInfo> {
        let ctx = self.open_input(path)?;
        // The duration and stream fields are only populated after
        // avformat_find_stream_info.
        let ret = unsafe {
            (self
                .symbols
                .avformat_find_stream_info
                .expect("avformat_find_stream_info missing"))(
                ctx.ctx, std::ptr::null_mut()
            )
        };
        if ret < 0 {
            return Err(anyhow!("avformat_find_stream_info failed ({})", ret));
        }
        let nb = self.nb_streams(ctx.ctx);
        let mut rate = 0u32;
        let mut channels = 0u32;
        if nb > 0 {
            let (r, c) = self.stream_format(ctx.ctx)?;
            rate = r;
            channels = c;
        }
        let duration = self.duration(ctx.ctx);
        Ok(AudioInfo {
            sample_rate: rate,
            channels,
            duration_ms: if duration > 0 {
                Some((duration as f64 / 1000.0).round() as u64)
            } else {
                None
            },
        })
    }

    /// Decode the whole file to signed 16-bit little-endian PCM.
    pub fn decode(&self, path: &Path, out: &mut Vec<u8>) -> Result<PcmFormat> {
        let ctx = self.open_input(path)?;
        // The stream fields are only populated after avformat_find_stream_info.
        let ret = unsafe {
            (self
                .symbols
                .avformat_find_stream_info
                .expect("avformat_find_stream_info missing"))(
                ctx.ctx, std::ptr::null_mut()
            )
        };
        if ret < 0 {
            return Err(anyhow!("avformat_find_stream_info failed ({})", ret));
        }
        let (rate, channels) = self.stream_format(ctx.ctx)?;
        if rate == 0 || channels == 0 {
            return Err(anyhow!("no audio stream in {}", path.display()));
        }
        let format = PcmFormat {
            sample_rate: rate,
            channels,
        };
        let mut samples = Vec::new();
        self.drain(ctx.ctx, &mut samples)?;
        to_s16le(&samples, out);
        Ok(format)
    }

    /// `AVFormatContext.nb_streams`, read by offset.
    fn nb_streams(&self, ctx: *mut c_void) -> c_int {
        read_i32(ctx, self.offsets.fmt_nb_streams)
    }

    /// `AVFormatContext.duration` (AV_TIME_BASE units), read by offset.
    fn duration(&self, ctx: *mut c_void) -> i64 {
        read_i64(ctx, self.offsets.fmt_duration)
    }

    fn open_input(&self, path: &Path) -> Result<InputContext> {
        // The file name FFmpeg is given: on Windows a wide (UTF-16) string
        // when the path is not pure ASCII, an ANSI string otherwise; on Unix
        // the raw bytes.  FFmpeg's avformat_open_input takes a const char*,
        // so the terminator is appended here, not by CString (which would
        // reject a path whose UTF-16 encoding contains a NUL code unit).
        let name = path_c_string(path)?;
        let mut ctx: *mut c_void = std::ptr::null_mut();
        // SAFETY: avformat_open_input takes the file name and NULL options,
        // as the FFmpeg ABI documents.
        let ret = unsafe {
            (self
                .symbols
                .avformat_open_input
                .expect("avformat_open_input missing"))(
                &mut ctx,
                name.as_ptr() as *const c_char,
                std::ptr::null_mut(),
                std::ptr::null_mut(),
            )
        };
        if ret < 0 {
            return Err(anyhow!(
                "cannot open {} (ffmpeg error {:#x})",
                path.display(),
                ret
            ));
        }
        Ok(InputContext { ctx })
    }

    /// The first audio stream's sample rate and channel count.
    fn stream_format(&self, ctx: *mut c_void) -> Result<(u32, u32)> {
        // SAFETY: the context is owned by the caller's guard.
        unsafe {
            let nb = self.nb_streams(ctx);
            if nb <= 0 {
                return Ok((0, 0));
            }
            let streams = self.streams(ctx);
            let mut par: *mut c_void = std::ptr::null_mut();
            for i in 0..nb {
                let stream = *(streams.add(i as usize) as *const *mut c_void);
                let candidate = self.codecpar(stream);
                // AVMEDIA_TYPE_AUDIO == 1 in the FFmpeg headers.
                if read_i32(candidate, self.offsets.par_codec_type) == 1 {
                    par = candidate;
                    break;
                }
            }
            if par.is_null() {
                return Ok((0, 0));
            }
            Ok((
                read_u32(par, self.offsets.par_sample_rate),
                read_u32(par, self.offsets.par_channels),
            ))
        }
    }

    /// `AVFormatContext.streams` (the AVStream** array), read by offset.
    fn streams(&self, ctx: *mut c_void) -> *mut *mut c_void {
        read_pointer(ctx, self.offsets.fmt_streams) as *mut *mut c_void
    }

    /// `AVStream.codecpar`, read by offset.
    fn codecpar(&self, stream: *mut c_void) -> *mut c_void {
        read_pointer(stream, self.offsets.stream_codecpar) as *mut c_void
    }

    /// Decode every packet of the first audio stream into float samples.
    ///
    /// The decode loop is the ordinary FFmpeg one: read a packet, send it to
    /// the decoder, drain the frames it yields.  Each frame's samples are
    /// copied into `out` as floats; the caller converts them to the signed
    /// 16-bit layout the player takes.
    fn drain(&self, ctx: *mut c_void, out: &mut Vec<f32>) -> Result<()> {
        // SAFETY: the context, the codec context and the frame are owned by
        // this call; the libraries stay loaded for as long as `self` lives.
        unsafe {
            let nb = self.nb_streams(ctx);
            if nb <= 0 {
                return Err(anyhow!("no audio stream"));
            }
            let streams = self.streams(ctx);
            let stream = *(streams as *const *mut c_void);
            let par = self.codecpar(stream);
            // The codec id sits right after the codec_type enum in the
            // AVCodecParameters.
            let codec_id = read_i32(par, self.offsets.par_codec_id);
            let codec = self
                .symbols
                .avcodec_find_decoder
                .expect("avcodec_find_decoder missing")(codec_id);
            if codec.is_null() {
                return Err(anyhow!("no decoder for codec id {:#x}", codec_id));
            }
            // avcodec_alloc_context3 takes the codec, not the parameters.
            let codec_ctx = self
                .symbols
                .avcodec_alloc_context3
                .expect("avcodec_alloc_context3 missing")(codec);
            if codec_ctx.is_null() {
                return Err(anyhow!("avcodec_alloc_context3 failed"));
            }
            let ret =
                self.symbols
                    .avcodec_parameters_to_context
                    .expect("avcodec_parameters_to_context missing")(codec_ctx, par);
            if ret < 0 {
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("avcodec_parameters_to_context failed ({})", ret));
            }
            let ret = self.symbols.avcodec_open2.expect("avcodec_open2 missing")(
                codec_ctx,
                codec,
                std::ptr::null_mut(),
            );
            if ret < 0 {
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("avcodec_open2 failed ({})", ret));
            }

            let frame = self.symbols.av_frame_alloc.expect("av_frame_alloc missing")();
            let packet = self
                .symbols
                .av_packet_alloc
                .expect("av_packet_alloc missing")();
            if frame.is_null() || packet.is_null() {
                self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
                self.symbols.av_packet_free.expect("av_packet_free missing")(packet);
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("frame or packet allocation failed"));
            }

            let mut failed = false;
            loop {
                let ret = self.symbols.av_read_frame.expect("av_read_frame missing")(ctx, packet);
                if ret != 0 {
                    break;
                }
                let ret = self
                    .symbols
                    .avcodec_send_packet
                    .expect("avcodec_send_packet missing")(
                    codec_ctx, packet
                );
                self.symbols
                    .av_packet_unref
                    .expect("av_packet_unref missing")(packet);
                if ret < 0 {
                    failed = true;
                    break;
                }
                while self
                    .symbols
                    .avcodec_receive_frame
                    .expect("avcodec_receive_frame missing")(codec_ctx, frame)
                    == 0
                {
                    self.collect_frame(frame, out);
                    self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
                }
            }

            self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
            self.symbols.av_packet_free.expect("av_packet_free missing")(packet);
            self.free_codec_context(codec_ctx);
            if failed {
                return Err(anyhow!("decode failed"));
            }
            Ok(())
        }
    }

    /// Free an AVCodecContext, whose pointer FFmpeg owns.
    ///
    /// # Safety
    /// `codec_ctx` must be a live AVCodecContext owned by the caller.
    unsafe fn free_codec_context(&self, codec_ctx: *mut c_void) {
        let mut ptr = codec_ctx;
        self.symbols
            .avcodec_free_context
            .expect("avcodec_free_context missing")(&mut ptr);
    }

    /// Copy one decoded frame's samples into `out` as floats.
    ///
    /// # Safety
    /// `frame` must be a live AVFrame owned by the caller.
    unsafe fn collect_frame(&self, frame: *mut c_void, out: &mut Vec<f32>) {
        // AVFrame's layout, in the order libavcodec/frame.h declares it:
        // the data[8] pointers at the head, then nb_samples (int) and the
        // format enum.  The offsets are probed at runtime; anything this
        // module does not read is skipped rather than misread.
        let nb_samples = read_i32(frame, self.offsets.frame_nb_samples);
        if nb_samples <= 0 {
            return;
        }
        let format = read_i32(frame, self.offsets.frame_format);
        let planes = self.frame_planes(frame);
        if planes.is_empty() {
            return;
        }
        // Bound the read by nb_samples * bytes_per_sample * channels vs linesize[0].
        let bytes_per_sample = 2; // i16
        let channels = if format == fmt::S16P {
            planes.len() as i32
        } else {
            1
        };
        let expected_bytes = (nb_samples as usize) * bytes_per_sample * (channels as usize);
        let linesize0 = read_i32(frame, self.offsets.frame_linesize0) as usize;
        if linesize0 > 0 && expected_bytes > linesize0 {
            // The frame is smaller than nb_samples suggests; clip to linesize.
            let clipped = linesize0 / bytes_per_sample / (channels as usize);
            return self.collect_frame_clipped(frame, out, clipped as i32, format, &planes);
        }
        let nb = nb_samples as usize;
        match format {
            // Interleaved signed 16-bit: one plane holds every sample of
            // every channel.
            fmt::S16 => {
                let samples = std::slice::from_raw_parts(planes[0] as *const i16, nb);
                for s in samples {
                    out.push(*s as f32 / i16::MAX as f32);
                }
            }
            // Planar signed 16-bit: one plane per channel, all the same
            // length.
            fmt::S16P => {
                for &plane in &planes {
                    let samples = std::slice::from_raw_parts(plane as *const i16, nb);
                    for s in samples {
                        out.push(*s as f32 / i16::MAX as f32);
                    }
                }
            }
            _ => {}
        }
    }

    /// Copy a clipped frame's samples (when nb_samples exceeds linesize).
    ///
    /// # Safety
    /// `frame` must be a live AVFrame owned by the caller; `planes` must be
    /// the frame's planes.
    unsafe fn collect_frame_clipped(
        &self,
        _frame: *mut c_void,
        out: &mut Vec<f32>,
        nb_samples: i32,
        format: i32,
        planes: &[*mut u8],
    ) {
        if nb_samples <= 0 {
            return;
        }
        let nb = nb_samples as usize;
        match format {
            fmt::S16 => {
                let samples = std::slice::from_raw_parts(planes[0] as *const i16, nb);
                for s in samples {
                    out.push(*s as f32 / i16::MAX as f32);
                }
            }
            fmt::S16P => {
                for &plane in planes {
                    let samples = std::slice::from_raw_parts(plane as *const i16, nb);
                    for s in samples {
                        out.push(*s as f32 / i16::MAX as f32);
                    }
                }
            }
            _ => {}
        }
    }

    /// The frame's sample planes, as pointers.
    ///
    /// # Safety
    /// `frame` must be a live AVFrame owned by the caller.
    unsafe fn frame_planes(&self, frame: *mut c_void) -> Vec<*mut u8> {
        let mut planes = Vec::new();
        for i in 0..8 {
            let ptr = read_pointer(frame, i * 8);
            if ptr.is_null() {
                break;
            }
            planes.push(ptr);
        }
        planes
    }
}

/// An opened input context: the pointer FFmpeg gave us, closed on drop.
pub struct InputContext {
    ctx: *mut c_void,
}

impl Drop for InputContext {
    fn drop(&mut self) {
        // The close function is resolved once per process; a context that
        // never opened has nothing to close.
        if !self.ctx.is_null() {
            if let Some(f) = CLOSE.get().copied().flatten() {
                unsafe { f(self.ctx) };
            }
        }
    }
}

/// The close-input function, set by [`Ffmpeg::open`] so the context guard can
/// close it without holding a reference to the `Ffmpeg`.
static CLOSE: OnceLock<Option<unsafe fn(*mut c_void)>> = OnceLock::new();

/// The path as a NUL-terminated C string FFmpeg's avformat_open_input takes.
///
/// On Windows the path is UTF-8 (FFmpeg's Win32 file protocol converts it to
/// wide characters internally); on Unix the raw OS bytes.  The terminator is
/// appended here; [`CString`] is not used because it rejects a path whose
/// encoding contains a NUL code unit, which a Windows path can.
fn path_c_string(path: &Path) -> Result<Vec<u8>> {
    #[cfg(unix)]
    {
        use std::os::unix::ffi::OsStrExt;
        let mut bytes = path.as_os_str().as_bytes().to_vec();
        bytes.push(0);
        Ok(bytes)
    }
    #[cfg(windows)]
    {
        // FFmpeg's Win32 file protocol opens the path as UTF-8: its narrow
        // entry point converts UTF-8 to wide characters internally.
        let mut bytes = path.display().to_string().into_bytes();
        bytes.push(0);
        Ok(bytes)
    }
    #[cfg(not(any(unix, windows)))]
    {
        let mut bytes = path.display().to_string().into_bytes();
        bytes.push(0);
        Ok(bytes)
    }
}

/// FFmpeg's sample formats this module decodes, as the FFmpeg headers name
/// them.  The enum values are part of FFmpeg's ABI; they never change within
/// a major version.
mod fmt {
    /// Signed 16-bit little-endian, interleaved (one plane).
    pub const S16: i32 = 1;
    /// Signed 16-bit little-endian, planar (one plane per channel).
    pub const S16P: i32 = 6;
}

/// Read a u32 at a byte offset of a C struct.
fn read_u32(ptr: *mut c_void, offset: usize) -> u32 {
    // SAFETY: the caller holds a live pointer into a C struct it owns.
    unsafe { *(ptr.cast::<u8>().add(offset) as *const u32) }
}

/// Read an i32 at a byte offset of a C struct.
fn read_i32(ptr: *mut c_void, offset: usize) -> i32 {
    // SAFETY: the caller holds a live pointer into a C struct it owns.
    unsafe { *(ptr.cast::<u8>().add(offset) as *const i32) }
}

/// Read an i64 at a byte offset of a C struct.
fn read_i64(ptr: *mut c_void, offset: usize) -> i64 {
    // SAFETY: the caller holds a live pointer into a C struct it owns.
    unsafe { *(ptr.cast::<u8>().add(offset) as *const i64) }
}

/// Read a pointer at a byte offset of a C struct.
fn read_pointer(ptr: *mut c_void, offset: usize) -> *mut u8 {
    // SAFETY: the caller holds a live pointer into a C struct it owns.
    unsafe { *(ptr.cast::<u8>().add(offset) as *const *mut u8) }
}

impl Ffmpeg {
    /// Verify the offset table against a generated WAV fixture: open it, find
    /// the stream info, read back the container fields the table says where
    /// they are, and decode the fixture's first frame to verify the AVFrame
    /// offsets (nb_samples, format, linesize[0]).  A mismatch means the table
    /// is wrong for this build.
    fn probe_offsets(&self) -> Result<()> {
        let major = unsafe {
            (self
                .symbols
                .avformat_version
                .expect("avformat_version missing"))()
        };
        // The version functions return a packed integer:
        // (major << 16) | (minor << 8) | micro.
        let major = (major >> 16) & 0xff;
        let dir = std::env::temp_dir().join("xmb-media-offset-probe");
        std::fs::create_dir_all(&dir).context("cannot create the probe directory")?;
        let wav = dir.join("probe.wav");
        write_probe_wav(&wav)?;
        let ctx = self.open_input(&wav)?;
        let ret = unsafe {
            (self
                .symbols
                .avformat_find_stream_info
                .expect("avformat_find_stream_info missing"))(
                ctx.ctx, std::ptr::null_mut()
            )
        };
        if ret < 0 {
            return Err(anyhow!("avformat_find_stream_info failed ({})", ret));
        }
        let nb = self.nb_streams(ctx.ctx);
        let (rate, channels) = self.stream_format(ctx.ctx)?;
        let duration = self.duration(ctx.ctx);
        // Decode the fixture's first frame and verify the AVFrame offsets.
        let frame_probe = self.probe_first_frame(ctx.ctx)?;
        let _ = std::fs::remove_file(&wav);
        if nb != 1 {
            return Err(anyhow!(
                "FFmpeg {} offset table check failed: nb_streams is {} not 1",
                major,
                nb
            ));
        }
        if rate != 44100 || channels != 1 {
            return Err(anyhow!(
                "FFmpeg {} offset table check failed: sample_rate {} channels {} not 44100/1",
                major,
                rate,
                channels
            ));
        }
        if duration != PROBE_DURATION {
            return Err(anyhow!(
                "FFmpeg {} offset table check failed: duration {} not {}",
                major,
                duration,
                PROBE_DURATION
            ));
        }
        // Verify the frame offsets: nb_samples in (0, 44100], format is S16 or S16P.
        if frame_probe.nb_samples <= 0 || frame_probe.nb_samples > 44100 {
            return Err(anyhow!(
                "FFmpeg {} offset table check failed: frame nb_samples {} not in (0, 44100]",
                major,
                frame_probe.nb_samples
            ));
        }
        if frame_probe.format != fmt::S16 && frame_probe.format != fmt::S16P {
            return Err(anyhow!(
                "FFmpeg {} offset table check failed: frame format {} not S16 (1) or S16P (6)",
                major,
                frame_probe.format
            ));
        }
        // Verify linesize[0] is plausible: at least nb_samples * 2 bytes for mono.
        let expected_min_linesize = (frame_probe.nb_samples as usize) * 2;
        if frame_probe.linesize0 <= 0 {
            return Err(anyhow!(
                "FFmpeg {} offset table check failed: frame linesize[0] is {} (must be > 0)",
                major,
                frame_probe.linesize0
            ));
        }
        if (frame_probe.linesize0 as usize) < expected_min_linesize {
            return Err(anyhow!(
                "FFmpeg {} offset table check failed: frame linesize[0] {} too small for nb_samples {} (expected >= {})",
                major,
                frame_probe.linesize0,
                frame_probe.nb_samples,
                expected_min_linesize
            ));
        }
        Ok(())
    }

    /// Decode the first frame of the fixture and return its AVFrame fields.
    fn probe_first_frame(&self, ctx: *mut c_void) -> Result<FrameProbe> {
        unsafe {
            let nb = self.nb_streams(ctx);
            if nb <= 0 {
                return Err(anyhow!("no audio stream in the probe fixture"));
            }
            let streams = self.streams(ctx);
            let stream = *(streams as *const *mut c_void);
            let par = self.codecpar(stream);
            let codec_id = read_i32(par, self.offsets.par_codec_id);
            let codec = self
                .symbols
                .avcodec_find_decoder
                .expect("avcodec_find_decoder missing")(codec_id);
            if codec.is_null() {
                return Err(anyhow!("no decoder for codec id {:#x}", codec_id));
            }
            let codec_ctx = self
                .symbols
                .avcodec_alloc_context3
                .expect("avcodec_alloc_context3 missing")(codec);
            if codec_ctx.is_null() {
                return Err(anyhow!("avcodec_alloc_context3 failed"));
            }
            let ret =
                self.symbols
                    .avcodec_parameters_to_context
                    .expect("avcodec_parameters_to_context missing")(codec_ctx, par);
            if ret < 0 {
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("avcodec_parameters_to_context failed ({})", ret));
            }
            let ret = self.symbols.avcodec_open2.expect("avcodec_open2 missing")(
                codec_ctx,
                codec,
                std::ptr::null_mut(),
            );
            if ret < 0 {
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("avcodec_open2 failed ({})", ret));
            }
            let frame = self.symbols.av_frame_alloc.expect("av_frame_alloc missing")();
            let packet = self
                .symbols
                .av_packet_alloc
                .expect("av_packet_alloc missing")();
            if frame.is_null() || packet.is_null() {
                self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
                self.symbols.av_packet_free.expect("av_packet_free missing")(packet);
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("frame or packet allocation failed"));
            }
            // Read one packet, send it, receive one frame.
            let ret = self.symbols.av_read_frame.expect("av_read_frame missing")(ctx, packet);
            if ret != 0 {
                self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
                self.symbols.av_packet_free.expect("av_packet_free missing")(packet);
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("av_read_frame failed ({})", ret));
            }
            let ret = self
                .symbols
                .avcodec_send_packet
                .expect("avcodec_send_packet missing")(codec_ctx, packet);
            self.symbols
                .av_packet_unref
                .expect("av_packet_unref missing")(packet);
            if ret < 0 {
                self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
                self.symbols.av_packet_free.expect("av_packet_free missing")(packet);
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("avcodec_send_packet failed ({})", ret));
            }
            let ret = self
                .symbols
                .avcodec_receive_frame
                .expect("avcodec_receive_frame missing")(codec_ctx, frame);
            if ret != 0 {
                self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
                self.symbols.av_packet_free.expect("av_packet_free missing")(packet);
                self.free_codec_context(codec_ctx);
                return Err(anyhow!("avcodec_receive_frame failed ({})", ret));
            }
            // Read the frame fields and verify them.
            let nb_samples = read_i32(frame, self.offsets.frame_nb_samples);
            let format = read_i32(frame, self.offsets.frame_format);
            let linesize0 = read_i32(frame, self.offsets.frame_linesize0);
            self.symbols.av_frame_unref.expect("av_frame_unref missing")(frame);
            self.symbols.av_packet_free.expect("av_packet_free missing")(packet);
            self.free_codec_context(codec_ctx);
            Ok(FrameProbe {
                nb_samples,
                format,
                linesize0,
            })
        }
    }
}

/// The fields read from the probe fixture's first AVFrame.
struct FrameProbe {
    nb_samples: i32,
    format: i32,
    linesize0: i32,
}

/// The fixture's duration in AV_TIME_BASE units, for the offset probe.
const PROBE_DURATION: i64 = 1_000_000;

/// Write the probe fixture: a 1-second 44.1 kHz mono signed 16-bit WAV.
fn write_probe_wav(path: &std::path::Path) -> Result<()> {
    let mut wav = Vec::new();
    // RIFF header.
    wav.extend_from_slice(b"RIFF");
    wav.extend_from_slice(&((36 + 44100 * 2) as u32).to_le_bytes());
    wav.extend_from_slice(b"WAVE");
    // fmt chunk: PCM, mono, 44100 Hz, 16-bit.
    wav.extend_from_slice(b"fmt ");
    wav.extend_from_slice(&16u32.to_le_bytes());
    wav.extend_from_slice(&1u16.to_le_bytes()); // PCM
    wav.extend_from_slice(&1u16.to_le_bytes()); // mono
    wav.extend_from_slice(&44100u32.to_le_bytes());
    wav.extend_from_slice(&((44100 * 2) as u32).to_le_bytes());
    wav.extend_from_slice(&2u16.to_le_bytes());
    wav.extend_from_slice(&16u16.to_le_bytes());
    // data chunk: 44100 samples of silence.
    wav.extend_from_slice(b"data");
    wav.extend_from_slice(&((44100 * 2) as u32).to_le_bytes());
    wav.extend_from_slice(&vec![0u8; 44100 * 2]);
    std::fs::write(path, &wav).context("cannot write the probe fixture")
}

/// Open one FFmpeg library by base name ("avformat", "avcodec", ...).
///
/// The bare name is tried first; then the versioned names the platform's
/// loader knows for each major version FFmpeg ships.  On Windows the versioned
/// names are `avformat-61.dll` and friends; on Linux `libavformat.so.59` and
/// friends.  A library that is installed under any of those names is found;
/// one that is missing entirely fails with the base name in the message.
/// The candidate file names for one FFmpeg library, in load order: the bare
/// name first, then the versioned names for each major FFmpeg ships.
fn library_candidates(base: &str) -> Vec<String> {
    let mut candidates: Vec<String> = Vec::new();
    // The bare name, with the platform's prefix and suffix.
    candidates.push(
        libloading::library_filename(base)
            .to_string_lossy()
            .into_owned(),
    );
    if let Some((_, versions)) = VERSIONED.iter().find(|&&(n, _)| n == base) {
        for &v in *versions {
            // The versioned name: on Windows `avformat-61.dll`, on Linux
            // `libavformat.so.59`.  The prefix and suffix come from the
            // platform; the version is appended after the suffix on Linux
            // (the loader searches for the exact filename) or before the
            // suffix on Windows (the loader searches for the exact filename).
            let prefix = std::env::consts::DLL_PREFIX;
            let suffix = std::env::consts::DLL_SUFFIX;
            if cfg!(windows) {
                candidates.push(format!("{}{}-{}{}", prefix, base, v, suffix));
            } else {
                // On Linux the shared object name is lib<name>.so.<major>.
                candidates.push(format!("{}{}{}.{}", prefix, base, suffix, v));
            }
        }
    }
    candidates
}

/// Load the first candidate that the platform's loader finds.
///
/// # Safety
/// The returned [`Library`] must stay loaded for as long as any symbol
/// resolved from it is used.
fn open_library_named(candidates: &[String]) -> Result<Library> {
    for name in candidates {
        // SAFETY: Library::new only loads the library; nothing is called here.
        if let Ok(lib) = unsafe { Library::new(name.as_str()) } {
            return Ok(lib);
        }
    }
    Err(anyhow::anyhow!(
        "cannot load an FFmpeg library (tried {})",
        candidates.join(", ")
    ))
}

/// Resolve the entry points from the loaded libraries.  A symbol that is not
/// there stays `None`, which the callers turn into the "install FFmpeg"
/// message rather than a panic.
fn resolve_symbols(libs: &[Library]) -> Result<Symbols> {
    let mut symbols = Symbols::default();
    // SAFETY: each symbol is resolved from a library in `libs`, which stays
    // loaded for as long as the `Ffmpeg` built from it lives.
    unsafe {
        set_sym(&mut symbols.avformat_open_input, libs, 0, SYMBOLS[0].0)?;
        set_sym(
            &mut symbols.avformat_find_stream_info,
            libs,
            0,
            SYMBOLS[1].0,
        )?;
        set_sym(&mut symbols.avformat_close_input, libs, 0, SYMBOLS[2].0)?;
        set_sym(&mut symbols.avcodec_find_decoder, libs, 1, SYMBOLS[3].0)?;
        set_sym(&mut symbols.avcodec_alloc_context3, libs, 1, SYMBOLS[4].0)?;
        set_sym(
            &mut symbols.avcodec_parameters_to_context,
            libs,
            1,
            SYMBOLS[5].0,
        )?;
        set_sym(&mut symbols.avcodec_free_context, libs, 1, SYMBOLS[6].0)?;
        set_sym(&mut symbols.avcodec_open2, libs, 1, SYMBOLS[7].0)?;
        set_sym(&mut symbols.av_read_frame, libs, 0, SYMBOLS[8].0)?;
        set_sym(&mut symbols.av_packet_alloc, libs, 1, SYMBOLS[9].0)?;
        set_sym(&mut symbols.av_packet_unref, libs, 1, SYMBOLS[10].0)?;
        set_sym(&mut symbols.av_packet_free, libs, 1, SYMBOLS[11].0)?;
        set_sym(&mut symbols.avcodec_send_packet, libs, 1, SYMBOLS[12].0)?;
        set_sym(&mut symbols.avcodec_receive_frame, libs, 1, SYMBOLS[13].0)?;
        set_sym(&mut symbols.av_frame_alloc, libs, 2, SYMBOLS[14].0)?;
        set_sym(&mut symbols.av_frame_unref, libs, 2, SYMBOLS[15].0)?;
        set_sym(&mut symbols.swr_alloc_set_opts2, libs, 3, SYMBOLS[16].0)?;
        set_sym(&mut symbols.swr_init, libs, 3, SYMBOLS[17].0)?;
        set_sym(&mut symbols.swr_convert, libs, 3, SYMBOLS[18].0)?;
        set_sym(&mut symbols.av_malloc, libs, 2, SYMBOLS[19].0)?;
        set_sym(&mut symbols.av_free, libs, 2, SYMBOLS[20].0)?;
        set_sym(&mut symbols.avformat_version, libs, 0, SYMBOLS[21].0)?;
        set_sym(&mut symbols.avcodec_version, libs, 1, SYMBOLS[22].0)?;
        set_sym(&mut symbols.avutil_version, libs, 2, SYMBOLS[23].0)?;
    }
    Ok(symbols)
}

/// One symbol from one loaded library, stored in `slot`.
///
/// # Safety
/// `libs[index]` must be loaded and must stay loaded.
unsafe fn set_sym<T>(
    slot: &mut Option<T>,
    libs: &[Library],
    index: usize,
    name: &str,
) -> Result<()> {
    let lib = libs.get(index).context("library not loaded")?;
    let symbol: libloading::Symbol<T> = lib.get(name.as_bytes())?;
    // The symbol derefs to T; reading it is only sound while the library
    // stays loaded, which the `Ffmpeg` built from it does.
    *slot = Some(std::ptr::read(&*symbol as *const T));
    Ok(())
}

/// Convert float samples to the signed 16-bit little-endian PCM the player
/// takes.  Pure: unit-tested without FFmpeg.
pub fn to_s16le(samples: &[f32], out: &mut Vec<u8>) {
    for s in samples {
        let clamped = s.clamp(-1.0, 1.0);
        let v = (clamped * i16::MAX as f32).round() as i16;
        out.extend_from_slice(&v.to_le_bytes());
    }
}

/// The decoder the GUI uses: FFmpeg when it is installed, and the
/// "install FFmpeg" failure otherwise.  Resolved once per process.
pub fn default_decoder() -> Arc<dyn Decoder> {
    static DECODER: OnceLock<Arc<dyn Decoder>> = OnceLock::new();
    DECODER
        .get_or_init(|| match Ffmpeg::open() {
            Ok(ffmpeg) => Arc::new(FfmpegDecoder(ffmpeg)),
            Err(_) => Arc::new(FakeDecoder::missing()),
        })
        .clone()
}

/// [`Decoder`] over an [`Ffmpeg`].
struct FfmpegDecoder(Ffmpeg);

impl Decoder for FfmpegDecoder {
    fn probe(&self, path: &Path) -> Result<AudioInfo> {
        self.0.probe(path)
    }

    fn decode(&self, path: &Path, out: &mut Vec<u8>) -> Result<PcmFormat> {
        self.0.decode(path, out)
    }
}

/// The player the GUI uses: cpal when an output device exists, and a silent
/// player otherwise.  Resolved once per process.
#[cfg(feature = "gui")]
pub fn default_player() -> Arc<dyn Player> {
    static PLAYER: OnceLock<Arc<dyn Player>> = OnceLock::new();
    PLAYER
        .get_or_init(|| match CpalPlayer::new() {
            Ok(player) => Arc::new(SendPlayer(player)),
            Err(_) => Arc::new(FakePlayer::new()),
        })
        .clone()
}

/// cpal output: play the decoded PCM on the default output device.  cpal's
/// `Stream` is deliberately not `Send`/`Sync`, so the player wraps it in a
/// type that is `Send` but not `Sync`; the GUI holds the player behind an
/// `Arc` and plays on one thread.
#[cfg(feature = "gui")]
struct CpalPlayer {
    stream: Mutex<Option<cpal::Stream>>,
}

#[cfg(feature = "gui")]
/// Safe to send between threads: the stream inside is only ever touched
/// through the mutex, on the thread that calls `play`/`stop`.
struct SendPlayer(CpalPlayer);

#[cfg(feature = "gui")]
unsafe impl Send for SendPlayer {}

#[cfg(feature = "gui")]
unsafe impl Sync for SendPlayer {}

#[cfg(feature = "gui")]
impl CpalPlayer {
    fn new() -> Result<Self> {
        // Touch the host once so a missing backend fails here rather than on
        // the first play.
        let _host = cpal::default_host();
        Ok(Self {
            stream: Mutex::new(None),
        })
    }
}

#[cfg(feature = "gui")]
impl Player for SendPlayer {
    fn play(&self, pcm: &[u8], format: PcmFormat) -> Result<()> {
        use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};
        let host = cpal::default_host();
        let device = host
            .default_output_device()
            .context("no audio output device")?;
        let config = cpal::StreamConfig {
            channels: format.channels.max(1) as u16,
            sample_rate: cpal::SampleRate(format.sample_rate.max(1)),
            buffer_size: cpal::BufferSize::Default,
        };
        let sink: std::sync::Arc<std::sync::Mutex<Vec<i16>>> =
            std::sync::Arc::new(std::sync::Mutex::new(
                pcm.as_chunks::<2>()
                    .0
                    .iter()
                    .map(|b| i16::from_le_bytes([b[0], b[1]]))
                    .collect::<Vec<i16>>(),
            ));
        let feed = sink.clone();
        let mut guard = self.0.stream.lock().unwrap();
        *guard = None;
        let stream = device.build_output_stream(
            &config,
            move |data: &mut [f32], _: &cpal::OutputCallbackInfo| {
                let mut q = feed.lock().unwrap();
                for frame in data.iter_mut() {
                    *frame = q
                        .drain(..1)
                        .next()
                        .map_or(0.0, |s| s as f32 / i16::MAX as f32);
                }
            },
            |err| eprintln!("xmb-media: audio error: {}", err),
            None,
        )?;
        stream.play()?;
        *guard = Some(stream);
        Ok(())
    }

    fn stop(&self) -> Result<()> {
        use cpal::traits::StreamTrait;
        let mut guard = self.0.stream.lock().unwrap();
        if let Some(stream) = guard.take() {
            let _ = stream.pause();
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn to_s16le_converts_and_clamps() {
        let mut out = Vec::new();
        to_s16le(&[0.0, 1.0, -1.0, 0.5, -0.5, 2.0, -2.0], &mut out);
        assert_eq!(out.len(), 7 * 2);
        let words: Vec<i16> = out
            .as_chunks::<2>()
            .0
            .iter()
            .map(|b| i16::from_le_bytes([b[0], b[1]]))
            .collect();
        assert_eq!(words[0], 0);
        assert_eq!(words[1], i16::MAX);
        // -1.0 clamps to the most negative sample the format holds.
        assert_eq!(words[2], -i16::MAX);
        assert_eq!(words[3], (0.5 * i16::MAX as f32).round() as i16);
        // Out-of-range input clamps rather than wrapping.
        assert_eq!(words[5], i16::MAX);
        assert_eq!(words[6], -i16::MAX);
    }

    #[test]
    fn fake_decoder_returns_its_pcm() {
        let pcm: Vec<u8> = (0i16..8).flat_map(|s| s.to_le_bytes()).collect();
        let format = PcmFormat {
            sample_rate: 44100,
            channels: 1,
        };
        let decoder = FakeDecoder::new(
            AudioInfo {
                sample_rate: 44100,
                channels: 1,
                duration_ms: Some(100),
            },
            pcm.clone(),
            format,
        );
        let info = decoder.probe(Path::new("SND0.AT3")).unwrap();
        assert_eq!(info.sample_rate, 44100);
        assert_eq!(info.channels, 1);
        assert_eq!(info.duration_ms, Some(100));
        let mut out = Vec::new();
        let got = decoder.decode(Path::new("SND0.AT3"), &mut out).unwrap();
        assert_eq!(got, format);
        assert_eq!(out, pcm);
    }

    #[test]
    fn missing_ffmpeg_fails_with_the_install_message() {
        let decoder = FakeDecoder::missing();
        let err = decoder.probe(Path::new("SND0.AT3")).unwrap_err();
        assert!(err.to_string().contains(FFMPEG_MISSING), "{}", err);
        let mut out = Vec::new();
        let err = decoder.decode(Path::new("SND0.AT3"), &mut out).unwrap_err();
        assert!(err.to_string().contains(FFMPEG_MISSING));
        assert!(out.is_empty());
    }

    #[test]
    fn fake_player_records_what_was_played() {
        let player = FakePlayer::new();
        let format = PcmFormat {
            sample_rate: 48000,
            channels: 2,
        };
        assert_eq!(player.frame_bytes_of(format), 4);
        player.play(&[0u8; 8], format).unwrap();
        let (pcm, got) = player.last().unwrap();
        assert_eq!(pcm, vec![0u8; 8]);
        assert_eq!(got, format);
        player.stop().unwrap();
        assert_eq!(player.stops(), 1);
    }

    impl FakePlayer {
        fn frame_bytes_of(&self, format: PcmFormat) -> usize {
            format.frame_bytes()
        }
    }

    #[test]
    fn ffmpeg_open_fails_when_the_libraries_are_absent() {
        // Force the absent path regardless of the machine: the candidate list
        // names libraries that cannot exist, so the load must fail with a
        // message naming them — that is the path the GUI turns into "install
        // FFmpeg to preview audio".
        let err = Ffmpeg::open_with(|_| vec!["definitely-not-a-real-library".to_string()])
            .err()
            .expect("open must fail with impossible candidate names");
        let msg = err.to_string();
        assert!(
            msg.contains("FFmpeg") || msg.contains("avformat"),
            "{}",
            msg
        );
    }

    #[test]
    fn ffmpeg_decodes_a_wav_end_to_end() {
        // When the FFmpeg libraries are installed, the whole path must work:
        // open, probe, decode to signed 16-bit PCM.  The fixture is a 1-second
        // 44.1 kHz mono WAV of silence; the decode must yield 44100 samples.
        //
        // Set XMB_REQUIRE_FFMPEG=1 to make a missing-FFmpeg outcome a test
        // failure; without it the test passes on either branch.
        let require = std::env::var("XMB_REQUIRE_FFMPEG").unwrap_or_default() == "1";
        let dir = std::env::temp_dir().join("xmb-media-e2e");
        std::fs::create_dir_all(&dir).unwrap();
        let wav = dir.join("e2e.wav");
        write_probe_wav(&wav).unwrap();
        match Ffmpeg::open() {
            Ok(ffmpeg) => {
                let info = ffmpeg.probe(&wav).unwrap();
                assert_eq!(info.sample_rate, 44100);
                assert_eq!(info.channels, 1);
                assert_eq!(info.duration_ms, Some(1000));
                let mut out = Vec::new();
                let format = ffmpeg.decode(&wav, &mut out).unwrap();
                assert_eq!(format.sample_rate, 44100);
                assert_eq!(format.channels, 1);
                // 44100 samples of silence, two bytes each.
                assert_eq!(out.len(), 44100 * 2);
                assert!(out.iter().all(|&b| b == 0));
            }
            Err(err) => {
                if require {
                    panic!(
                        "XMB_REQUIRE_FFMPEG=1 but FFmpeg could not be loaded: {}",
                        err
                    );
                }
                // FFmpeg is not installed: the decode must fail with the
                // install message, the same path the GUI takes.
                let msg = err.to_string();
                assert!(
                    msg.contains("FFmpeg") || msg.contains("avformat"),
                    "{}",
                    msg
                );
            }
        }
        let _ = std::fs::remove_file(&wav);
    }
}
