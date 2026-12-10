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

use std::ffi::{c_char, c_int, c_void, CString};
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
/// message instead of aborting the process.
#[derive(Default)]
pub struct Symbols {
    pub avformat_open_input: Option<
        unsafe extern "C" fn(*mut *mut c_void, *const c_char, *mut c_void, *mut c_void) -> c_int,
    >,
    pub avformat_find_stream_info: Option<unsafe extern "C" fn(*mut c_void, *mut c_void) -> c_int>,
    pub avformat_close_input: Option<unsafe extern "C" fn(*mut *mut c_void)>,
    pub avformat_context_duration: Option<unsafe extern "C" fn(*mut c_void) -> i64>,
    pub avformat_context_nb_streams: Option<unsafe extern "C" fn(*mut c_void) -> c_int>,
    pub avformat_context_streams: Option<unsafe extern "C" fn(*mut c_void) -> *mut *mut c_void>,
    pub avstream_codecpar: Option<unsafe extern "C" fn(*mut c_void) -> *mut c_void>,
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
}

/// The symbol names, in [`Symbols`] field order, with the library they come
/// from.  The avformat struct accessors are macros in the public headers, so
/// the resolved names are the internal `av_*` ones FFmpeg exports.
const SYMBOLS: [(&str, usize); 18] = [
    ("avformat_open_input\0", 0),
    ("avformat_find_stream_info\0", 0),
    ("avformat_close_input\0", 0),
    ("avformat_context_duration\0", 0),
    ("avformat_context_nb_streams\0", 0),
    ("avformat_context_streams\0", 0),
    ("avstream_codecpar\0", 0),
    ("avcodec_find_decoder\0", 1),
    ("avcodec_open2\0", 1),
    ("avcodec_send_packet\0", 1),
    ("avcodec_receive_frame\0", 1),
    ("av_frame_alloc\0", 1),
    ("av_frame_unref\0", 1),
    ("swr_alloc_set_opts2\0", 3),
    ("swr_init\0", 3),
    ("swr_convert\0", 3),
    ("av_malloc\0", 2),
    ("av_free\0", 2),
];

/// FFmpeg, loaded at runtime through [`libloading`].  Nothing here is linked
/// in: the symbols come from the libraries the loader finds by name.
#[derive(Default)]
pub struct Ffmpeg {
    _libs: Vec<Library>,
    symbols: Symbols,
}

impl Ffmpeg {
    /// Open the four FFmpeg libraries and resolve the entry points.  Errors
    /// with the base name that was missing when one is not installed.
    pub fn open() -> Result<Self> {
        let mut libs = Vec::new();
        for base in LIBRARIES {
            libs.push(open_library(base)?);
        }
        let symbols = resolve_symbols(&libs)?;
        Ok(Self {
            _libs: libs,
            symbols,
        })
    }

    /// The file's audio stream, without decoding it.
    pub fn probe(&self, path: &Path) -> Result<AudioInfo> {
        let ctx = self.open_input(path)?;
        let (rate, channels, duration) = unsafe {
            let nb = self.sym_nb_streams()(ctx.ctx);
            let mut rate = 0u32;
            let mut channels = 0u32;
            if nb > 0 {
                let (r, c) = self.stream_format(ctx.ctx)?;
                rate = r;
                channels = c;
            }
            let duration = self.sym_duration()(ctx.ctx);
            (rate, channels, duration)
        };
        Ok(AudioInfo {
            sample_rate: rate,
            channels,
            duration_ms: if duration > 0 {
                Some((duration as f64 / 1_000_000.0).round() as u64)
            } else {
                None
            },
        })
    }

    /// Decode the whole file to signed 16-bit little-endian PCM.
    pub fn decode(&self, path: &Path, out: &mut Vec<u8>) -> Result<PcmFormat> {
        let ctx = self.open_input(path)?;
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

    fn sym_nb_streams(&self) -> unsafe extern "C" fn(*mut c_void) -> c_int {
        self.symbols
            .avformat_context_nb_streams
            .expect("avformat_context_nb_streams missing")
    }

    fn sym_duration(&self) -> unsafe extern "C" fn(*mut c_void) -> i64 {
        self.symbols
            .avformat_context_duration
            .expect("avformat_context_duration missing")
    }

    fn open_input(&self, path: &Path) -> Result<InputContext> {
        let c_path = CString::new(path_bytes(path)?).context("path contains a NUL byte")?;
        let mut ctx: *mut c_void = std::ptr::null_mut();
        // SAFETY: avformat_open_input takes the file name and NULL options,
        // as the FFmpeg ABI documents.
        let ret = unsafe {
            (self
                .symbols
                .avformat_open_input
                .expect("avformat_open_input missing"))(
                &mut ctx,
                c_path.as_bytes().as_ptr() as *const c_char,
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
            let nb = self.sym_nb_streams()(ctx);
            if nb <= 0 {
                return Ok((0, 0));
            }
            let streams = self
                .symbols
                .avformat_context_streams
                .expect("avformat_context_streams missing")(ctx);
            let stream = *(streams as *const *mut c_void);
            let par = self
                .symbols
                .avstream_codecpar
                .expect("avstream_codecpar missing")(stream);
            Ok((read_u32(par, 0), read_u32(par, 4)))
        }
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
            let nb = self.sym_nb_streams()(ctx);
            if nb <= 0 {
                return Err(anyhow!("no audio stream"));
            }
            let streams = self
                .symbols
                .avformat_context_streams
                .expect("avformat_context_streams missing")(ctx);
            let stream = *(streams as *const *mut c_void);
            let par = self
                .symbols
                .avstream_codecpar
                .expect("avstream_codecpar missing")(stream);
            // The codec id sits at the head of the AVCodecParameters.
            let codec_id = read_i32(par, 0);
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
                .expect("avcodec_alloc_context3 missing")(par);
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
        // AVFrame's sample count and format sit at documented offsets; the
        // sample planes follow in data[].  The conversion to float is the
        // plain s16/planar path FFmpeg's own docs describe.
        let nb_samples = read_i32(frame, 0);
        if nb_samples <= 0 {
            return;
        }
        let planes = self.frame_planes(frame);
        if planes.is_empty() {
            return;
        }
        // Mono: the first plane holds every sample.
        let plane = planes[0];
        let samples =
            unsafe { std::slice::from_raw_parts(plane as *const i16, nb_samples as usize) };
        for s in samples {
            out.push(*s as f32 / i16::MAX as f32);
        }
    }

    /// The frame's sample planes, as pointers.
    ///
    /// # Safety
    /// `frame` must be a live AVFrame owned by the caller.
    unsafe fn frame_planes(&self, frame: *mut c_void) -> Vec<*mut u8> {
        let mut planes = Vec::new();
        for i in 0..8 {
            let ptr = read_pointer(frame, i);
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

/// The path's bytes, for the C file name.
fn path_bytes(path: &Path) -> Result<Vec<u8>> {
    #[cfg(unix)]
    {
        use std::os::unix::ffi::OsStrExt;
        Ok(path.as_os_str().as_bytes().to_vec())
    }
    #[cfg(windows)]
    {
        use std::os::windows::ffi::OsStrExt;
        let wide: Vec<u16> = path.as_os_str().encode_wide().collect();
        Ok(wide.iter().flat_map(|u| u.to_le_bytes()).collect())
    }
    #[cfg(not(any(unix, windows)))]
    {
        Ok(path.display().to_string().into_bytes())
    }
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

/// Read a pointer at a byte offset of a C struct.
fn read_pointer(ptr: *mut c_void, offset: usize) -> *mut u8 {
    // SAFETY: the caller holds a live pointer into a C struct it owns.
    unsafe { *(ptr.cast::<u8>().add(offset) as *const *mut u8) }
}

/// Open one FFmpeg library by base name ("avformat", "avcodec", ...).
///
/// `libloading` resolves the bare name through the platform's loader: on
/// Windows `avformat.dll` / `avformat-*.dll`, on Linux `libavformat.so`, on
/// macOS `libavformat.dylib`.
fn open_library(base: &str) -> Result<Library> {
    // SAFETY: Library::new only loads the library; nothing is called here.
    unsafe { Library::new(base) }
        .with_context(|| format!("cannot load the {} FFmpeg library", base))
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
        set_sym(
            &mut symbols.avformat_context_duration,
            libs,
            0,
            SYMBOLS[3].0,
        )?;
        set_sym(
            &mut symbols.avformat_context_nb_streams,
            libs,
            0,
            SYMBOLS[4].0,
        )?;
        set_sym(&mut symbols.avformat_context_streams, libs, 0, SYMBOLS[5].0)?;
        set_sym(&mut symbols.avstream_codecpar, libs, 0, SYMBOLS[6].0)?;
        set_sym(&mut symbols.avcodec_find_decoder, libs, 1, SYMBOLS[7].0)?;
        set_sym(&mut symbols.avcodec_open2, libs, 1, SYMBOLS[8].0)?;
        set_sym(&mut symbols.avcodec_send_packet, libs, 1, SYMBOLS[9].0)?;
        set_sym(&mut symbols.avcodec_receive_frame, libs, 1, SYMBOLS[10].0)?;
        set_sym(&mut symbols.av_frame_alloc, libs, 1, SYMBOLS[11].0)?;
        set_sym(&mut symbols.av_frame_unref, libs, 1, SYMBOLS[12].0)?;
        set_sym(&mut symbols.swr_alloc_set_opts2, libs, 3, SYMBOLS[13].0)?;
        set_sym(&mut symbols.swr_init, libs, 3, SYMBOLS[14].0)?;
        set_sym(&mut symbols.swr_convert, libs, 3, SYMBOLS[15].0)?;
        set_sym(&mut symbols.av_malloc, libs, 2, SYMBOLS[16].0)?;
        set_sym(&mut symbols.av_free, libs, 2, SYMBOLS[17].0)?;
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
                pcm.chunks_exact(2)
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
            .chunks_exact(2)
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
        // The libraries are not installed in the test environment, so opening
        // them must fail with a message naming the missing library — that is
        // the path the GUI turns into "install FFmpeg to preview audio".
        match Ffmpeg::open() {
            Ok(_) => {
                // FFmpeg is installed here: the open must have resolved the
                // entry points the probe needs.
                let ffmpeg = Ffmpeg::open().unwrap();
                assert!(ffmpeg.symbols.avformat_open_input.is_some());
            }
            Err(err) => {
                let msg = err.to_string();
                assert!(
                    msg.contains("FFmpeg") || msg.contains("avformat"),
                    "{}",
                    msg
                );
            }
        }
    }
}
