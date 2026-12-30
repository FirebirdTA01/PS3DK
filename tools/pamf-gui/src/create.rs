//! A new PAMF from an H.264 file and, if wanted, a sound file.

use std::path::{Path, PathBuf};
use std::sync::Arc;

use pamftool::{create_pamf, video_facts, CreateError, CreateOptions, FrameRate, VideoFacts, DEFAULT_MUX_RATE, FRAME_RATES, MAX_ENTRY_PICTURES, MAX_MUX_RATE};

use crate::input::Input;
use crate::inspect::{known, size_facts, Fact};
use crate::sound::Sound;

/// A video file that was read.
#[derive(Debug)]
pub struct Video {
    pub data: Vec<u8>,
    pub facts: VideoFacts,
}

impl Video {
    /// The size of the picture, in the words that an opened PAMF is shown with.
    pub fn size(&self) -> Vec<Fact> {
        size_facts(self.facts.coded_size, self.facts.cut_off)
    }

    /// What the window shows about the file.
    pub fn shown_facts(&self) -> Vec<Fact> {
        let f = &self.facts;
        let rate = match (f.frame_rate(None), f.stated_rate) {
            (Ok(rate), _) => rate.name().into(),
            (_, Some((num, den))) => format!("{num}/{den}"),
            _ => "not stated".into(),
        };
        let mut facts = self.size();
        facts.extend([
            known("Profile and level", format!("{}, {}.{}", f.profile, f.level / 10, f.level % 10)),
            known("Pictures per second", rate),
            known("Pictures", f.pictures.to_string()),
            known("Entry points", f.entry_points.to_string()),
            known("Longest way to the next", format!("{} pictures, from picture {} (the most is {MAX_ENTRY_PICTURES})", f.longest_entry.1, f.longest_entry.0)),
            known("Largest picture", format!("{} bytes, picture {}", f.largest_picture.1, f.largest_picture.0)),
        ]);
        facts
    }
}

/// Where in the window a problem is shown.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Place {
    Video,
    Sound,
    FrameRate,
    MuxRate,
}

/// Something that stands in the way of the new file, and what helps.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Problem {
    pub place: Place,
    pub text: String,
}

/// A frozen snapshot of ready inputs and settings that builds a PAMF.
pub struct CreateJob {
    video: Arc<Video>,
    sound: Option<Arc<Sound>>,
    options: CreateOptions,
}

impl CreateJob {
    /// Make the PAMF bytes in memory, explaining errors in the words of the window.
    pub fn run(self) -> Result<Vec<u8>, Problem> {
        create_pamf(&self.video.data, self.sound.as_ref().map(|s| &s.lpcm[..]), &self.options).map_err(|e| explain(&e))
    }
}

/// The settings and inputs of a new PAMF.
pub struct Create {
    video: Input<Video>,
    sound: Input<Sound>,
    // Preserve the original spelling even for rates we cannot use.
    pub(crate) frame_rate: Option<String>,
    /// In units of 50 bytes per second.
    pub(crate) mux_rate: Option<u32>,
}

impl Default for Create {
    fn default() -> Self {
        Create {
            video: Input::default(),
            sound: Input::default(),
            frame_rate: None,
            mux_rate: None,
        }
    }
}

impl Create {
    pub fn video(&self) -> &Input<Video> {
        &self.video
    }

    pub fn sound(&self) -> &Input<Sound> {
        &self.sound
    }

    pub fn frame_rate(&self) -> Option<FrameRate> {
        self.frame_rate.as_deref().and_then(FrameRate::from_name)
    }

    pub fn mux_rate(&self) -> u32 {
        self.mux_rate.unwrap_or(DEFAULT_MUX_RATE)
    }

    /// The highest data rate of the new file.
    pub fn bytes_per_second(&self) -> u64 {
        u64::from(self.mux_rate()) * 50
    }

    pub fn choose_video(&mut self, path: PathBuf) {
        self.video.choose(path, |data, _| {
            let facts = video_facts(&data).map_err(|e| explain(&e.into()).text)?;
            Ok(Video { data, facts })
        });
    }

    pub fn remove_video(&mut self) {
        self.video.clear();
    }

    pub fn choose_sound(&mut self, path: PathBuf) {
        let named_wav = path.extension().is_some_and(|e| e.eq_ignore_ascii_case("wav"));
        self.sound.choose(path, move |data, _| Sound::read(data, named_wav));
    }

    pub fn remove_sound(&mut self) {
        self.sound.clear();
    }

    pub fn set_frame_rate(&mut self, rate: Option<FrameRate>) {
        self.frame_rate = rate.map(|r| r.name().to_owned());
    }

    pub fn set_mux_rate(&mut self, rate: u32) {
        self.mux_rate = Some(rate);
    }

    pub fn use_default_mux_rate(&mut self) {
        self.mux_rate = None;
    }

    /// Whether `output` is one of the input files, see [`Input::is_at`].
    pub fn is_input(&self, output: &Path) -> bool {
        self.video.is_at(output) || self.sound.is_at(output)
    }

    /// The input files that must never be overwritten.
    pub fn sources(&self) -> Vec<PathBuf> {
        [self.video.path(), self.sound.path()].into_iter().flatten().map(Path::to_owned).collect()
    }

    /// What is wrong with the inputs and settings, each at its place.  A file that is
    /// not chosen or still being read is no problem, see [`Self::is_ready`].
    pub fn problems(&self) -> Vec<Problem> {
        let refused = |place, text: Option<&str>| text.map(|text| Problem { place, text: text.into() });
        let mut all: Vec<Problem> = refused(Place::Video, self.video.refusal()).into_iter().collect();
        if let Some(video) = self.video.ready() {
            all.extend(video.facts.check_pictures().err().map(|e| explain(&e)));
            if let Some(name) = self.frame_rate.as_ref().filter(|_| self.frame_rate().is_none()) {
                all.push(Problem {
                    place: Place::FrameRate,
                    text: format!("Unknown frame rate {name:?}. Saving keeps it. Choose a rate before creating the PAMF."),
                });
            } else {
                all.extend(video.facts.frame_rate(self.frame_rate()).err().map(|e| explain(&e)));
            }
        }
        all.extend(refused(Place::Sound, self.sound.refusal()));
        if self.mux_rate() == 0 || self.mux_rate() > MAX_MUX_RATE {
            all.push(explain(&CreateError::MuxRateOutOfRange(self.mux_rate())));
        }
        all
    }

    /// Whether the file can be made now.
    pub fn is_ready(&self) -> bool {
        let sound = self.sound.path().is_none() || self.sound.ready().is_some();
        self.video.ready().is_some() && sound && self.problems().is_empty()
    }

    /// Snapshot the ready inputs and settings into a job that makes the PAMF bytes.
    pub fn job(&self) -> Option<CreateJob> {
        if !self.is_ready() {
            return None;
        }
        let video = self.video.ready()?.clone();
        let sound = self.sound.ready().cloned();
        let options = CreateOptions { frame_rate: self.frame_rate(), mux_rate: self.mux_rate() };
        Some(CreateJob { video, sound, options })
    }

    /// Take what the background reads have finished.  Call it in every frame.
    pub fn poll(&mut self) {
        self.video.poll();
        self.sound.poll();
    }

    /// Whether [`Self::poll`] must be called again soon.
    pub fn is_busy(&self) -> bool {
        self.video.is_reading() || self.sound.is_reading()
    }
}

/// The error in the words of the window: pamftool names its command line options.
pub fn explain(e: &CreateError) -> Problem {
    let rates = || FRAME_RATES.map(FrameRate::name).join(", ");
    let (place, text) = match e {
        CreateError::FrameRateNeeded => (Place::FrameRate, "The video states no fixed frame rate. Choose the one that it was encoded with.".into()),
        CreateError::FrameRateUnsupported { num, den } => (
            Place::Video,
            format!("The video states {num}/{den} pictures per second, which a PAMF cannot name. Encode it again with one of {}.", rates()),
        ),
        CreateError::FrameRateConflict { stream, option } => {
            (Place::FrameRate, format!("The video states {stream} pictures per second, not {option}. Choose \"From the video\"."))
        }
        CreateError::MuxRateOutOfRange(_) => (Place::MuxRate, format!("The mux rate must be from 1 to {MAX_MUX_RATE}.")),
        CreateError::RateTooLow { stream, time, rate } => (
            Place::MuxRate,
            format!(
                "The {stream} for {time:.3} s cannot arrive in time at {} bytes per second. Raise the mux rate{}.",
                u64::from(*rate) * 50,
                // A smaller video does not help when it is the sound that is late.
                if *stream == "video" { ", or encode the video with a lower bit rate" } else { "" }
            ),
        ),
        CreateError::EntryTooLong(count, picture) => (
            Place::Video,
            format!(
                "There are {count} pictures from the entry point at picture {picture} to the next one; the most is {MAX_ENTRY_PICTURES}. An entry point is an IDR picture with its SPS and PPS. Encode the video with a shorter keyframe interval and repeated headers (x264: --keyint {MAX_ENTRY_PICTURES} or less, and --repeat-headers)."
            ),
        ),
        CreateError::PictureTooLarge { .. } => (Place::Video, format!("{e}; encode the video with a lower bit rate")),
        CreateError::LpcmEmpty | CreateError::LpcmPartialUnit(_) => (Place::Sound, e.to_string()),
        CreateError::Avc(e) => (Place::Video, format!("The video cannot be used: {e}")),
        CreateError::NoMemory(_) | CreateError::ReferenceTooFar(_) | CreateError::TooLong(_) | CreateError::ReadBack(_) => (Place::Video, e.to_string()),
    };
    Problem { place, text }
}
