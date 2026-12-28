//! The preview: what is played, sample by sample, and the sound device.

use std::ops::Range;
use std::sync::atomic::{AtomicBool, AtomicUsize, Ordering};
use std::sync::Arc;

use cpal::traits::{DeviceTrait, HostTrait, StreamTrait};
use vagconv::{vag_info, VagPlayer, VAG_SAMPLES_PER_BLOCK};

/// The highest sample rate that is played.  A header can claim up to 4 GHz, and
/// the device callback would then decode thousands of blocks for every sample.
pub const MAX_RATE: u32 = 384_000;

/// Sound that comes one frame at a time.
pub enum Source {
    /// Samples up to `end`, once.
    Pcm { channels: Arc<Vec<Vec<i16>>>, at: usize, end: usize },
    /// Encoded blocks as a player decodes them.  With a loop it never ends.
    Vag { players: Vec<VagPlayer>, blocks: Vec<[i16; VAG_SAMPLES_PER_BLOCK]>, used: usize },
}

impl Source {
    pub fn pcm(channels: Arc<Vec<Vec<i16>>>) -> Source {
        let all = 0..channels[0].len();
        Source::pcm_part(channels, all)
    }

    /// A part of the sound; what is behind its end is left out.
    pub fn pcm_part(channels: Arc<Vec<Vec<i16>>>, part: Range<usize>) -> Source {
        let end = part.end.min(channels[0].len());
        Source::Pcm { channels, at: part.start, end }
    }

    /// Play encoded files, one per channel, from the block that holds sample
    /// `from`.  What is before it is decoded too, because the samples that
    /// follow depend on it.
    pub fn vag(files: &[Vec<u8>], from: usize) -> Result<Source, String> {
        for file in files {
            let samples = vag_info(file).map_err(|e| e.to_string())?.samples;
            if from > samples {
                return Err(format!("sample {from} is behind the end of the sound, {samples}"));
            }
        }
        let mut players = files.iter().map(|f| VagPlayer::new(f)).collect::<Result<Vec<_>, _>>().map_err(|e| e.to_string())?;
        for player in &mut players {
            for _ in 0..from / VAG_SAMPLES_PER_BLOCK {
                player.next();
            }
        }
        let blocks = vec![[0; VAG_SAMPLES_PER_BLOCK]; players.len()];
        Ok(Source::Vag { players, blocks, used: VAG_SAMPLES_PER_BLOCK })
    }

    /// The next sample of every channel; a single channel goes to both sides.
    fn next_frame(&mut self) -> Option<[i16; 2]> {
        match self {
            Source::Pcm { channels, at, end } => {
                if *at >= *end {
                    return None;
                }
                let frame = [channels[0][*at], channels[channels.len() - 1][*at]];
                *at += 1;
                Some(frame)
            }
            Source::Vag { players, blocks, used } => {
                if *used == VAG_SAMPLES_PER_BLOCK {
                    // In place: the device callback should not allocate.
                    for (block, player) in blocks.iter_mut().zip(players) {
                        *block = player.next()?;
                    }
                    *used = 0;
                }
                let frame = [blocks[0][*used], blocks[blocks.len() - 1][*used]];
                *used += 1;
                Some(frame)
            }
        }
    }

    /// The place in the sound of the sample that comes next.
    fn position(&self) -> usize {
        match self {
            Source::Pcm { at, .. } => *at,
            Source::Vag { players, used, .. } => (players[0].next_sample() + used).saturating_sub(VAG_SAMPLES_PER_BLOCK),
        }
    }
}

/// What the window can see of a running preview.
#[derive(Debug, Default)]
pub struct Progress {
    start: AtomicUsize,
    position: AtomicUsize,
    finished: AtomicBool,
    failed: AtomicBool,
}

impl Progress {
    pub fn position(&self) -> usize {
        self.position.load(Ordering::Relaxed)
    }
    /// The sample that it started with.
    pub fn start(&self) -> usize {
        self.start.load(Ordering::Relaxed)
    }
    pub fn is_finished(&self) -> bool {
        self.finished.load(Ordering::Relaxed)
    }
    /// The device went away.
    pub fn has_failed(&self) -> bool {
        self.failed.load(Ordering::Relaxed)
    }
}

/// Turns a source into the rate and the channels of the device.  At the same
/// rate every sample goes through unchanged; at another one the values between
/// two samples lie on a straight line.
pub struct Renderer {
    source: Source,
    rate: u64,
    device_rate: u64,
    now: Option<[i16; 2]>,
    next: Option<[i16; 2]>,
    /// The way from `now` to `next`, in 1/`device_rate`.
    phase: u64,
    progress: Arc<Progress>,
}

impl Renderer {
    pub fn new(mut source: Source, rate: u32, device_rate: u32, progress: Arc<Progress>) -> Result<Renderer, String> {
        if rate > MAX_RATE {
            return Err(format!("{rate} Hz is too high for the preview, which goes up to {MAX_RATE} Hz"));
        }
        // Known before the device asks for its first buffer.
        let start = source.position();
        progress.start.store(start, Ordering::Relaxed);
        progress.position.store(start, Ordering::Relaxed);
        let (now, next) = (source.next_frame(), source.next_frame());
        Ok(Renderer { source, rate: rate.into(), device_rate: device_rate.max(1).into(), now, next, phase: 0, progress })
    }

    /// Fill a buffer of the device, `width` samples per frame, from -1 to 1.
    pub fn render(&mut self, out: &mut [f32], width: usize) {
        for frame in out.chunks_mut(width.max(1)) {
            let [left, right] = self.step();
            if frame.len() == 1 {
                frame[0] = (left + right) / 2.0;
                continue;
            }
            frame.fill(0.0);
            (frame[0], frame[1]) = (left, right);
        }
        self.progress.position.store(self.source.position(), Ordering::Relaxed);
        self.progress.finished.store(self.now.is_none(), Ordering::Relaxed);
    }

    fn step(&mut self) -> [f32; 2] {
        let Some(now) = self.now else { return [0.0; 2] };
        let next = self.next.unwrap_or([0; 2]);
        let part = self.phase as f32 / self.device_rate as f32;
        let value = |c: usize| (f32::from(now[c]) + (f32::from(next[c]) - f32::from(now[c])) * part) / 32768.0;
        let out = [value(0), value(1)];
        self.phase += self.rate;
        while self.phase >= self.device_rate {
            self.phase -= self.device_rate;
            self.now = self.next;
            self.next = self.source.next_frame();
        }
        out
    }
}

/// A running preview; it stops when this is dropped.
pub struct Playing {
    pub progress: Arc<Progress>,
    _stream: Option<cpal::Stream>,
}

impl Playing {
    /// A preview without a device, for tests.
    pub fn silent(progress: Arc<Progress>) -> Playing {
        Playing { progress, _stream: None }
    }
}

/// Starts previews.  The window works without one that succeeds.
pub trait Output {
    fn start(&self, source: Source, rate: u32) -> Result<Playing, String>;
}

/// The default sound device, opened anew for each preview.
pub struct Device;

impl Output for Device {
    fn start(&self, source: Source, rate: u32) -> Result<Playing, String> {
        let device = cpal::default_host().default_output_device().ok_or("no sound device")?;
        // The device's own rate: many refuse any other.
        let config = device.default_output_config().map_err(|e| format!("the sound device: {e}"))?;
        let progress = Arc::new(Progress::default());
        let renderer = Renderer::new(source, rate, config.sample_rate().0, progress.clone())?;
        let stream = match config.sample_format() {
            cpal::SampleFormat::F32 => build::<f32>(&device, &config.into(), renderer),
            cpal::SampleFormat::I16 => build::<i16>(&device, &config.into(), renderer),
            cpal::SampleFormat::U16 => build::<u16>(&device, &config.into(), renderer),
            cpal::SampleFormat::I32 => build::<i32>(&device, &config.into(), renderer),
            other => return Err(format!("the sound device wants {other} samples, which are not supported")),
        }
        .map_err(|e| format!("the sound device: {e}"))?;
        stream.play().map_err(|e| format!("the sound device: {e}"))?;
        Ok(Playing { progress, _stream: Some(stream) })
    }
}

fn build<T: cpal::SizedSample + cpal::FromSample<f32>>(
    device: &cpal::Device,
    config: &cpal::StreamConfig,
    mut renderer: Renderer,
) -> Result<cpal::Stream, cpal::BuildStreamError> {
    let width = usize::from(config.channels);
    let progress = renderer.progress.clone();
    let mut buffer = Vec::new();
    device.build_output_stream(
        config,
        move |data: &mut [T], _: &cpal::OutputCallbackInfo| {
            buffer.resize(data.len(), 0.0f32);
            renderer.render(&mut buffer, width);
            for (to, from) in data.iter_mut().zip(&buffer) {
                *to = T::from_sample(*from);
            }
        },
        move |_| progress.failed.store(true, Ordering::Relaxed),
        None,
    )
}
