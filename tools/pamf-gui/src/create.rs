//! A new PAMF from an H.264 file and, if wanted, a sound file.

use std::path::{Path, PathBuf};

use pamftool::{create_pamf, video_facts, CreateError, CreateOptions, FrameRate, VideoFacts, DEFAULT_MUX_RATE, FRAME_RATES, MAX_ENTRY_PICTURES, MAX_MUX_RATE};

use crate::input::Input;
use crate::inspect::{known, size_facts, Fact};
use crate::sound::Sound;
use crate::task::Task;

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

/// The settings and inputs of a new PAMF.
pub struct Create {
    video: Input<Video>,
    sound: Input<Sound>,
    /// `None` takes the rate from the video.
    frame_rate: Option<FrameRate>,
    /// In units of 50 bytes per second.
    mux_rate: u32,
    task: Task<Result<Vec<u8>, CreateError>>,
    /// What only making the file has shown, until something changes.
    failed: Option<Problem>,
    made: Option<Vec<u8>>,
}

impl Default for Create {
    fn default() -> Self {
        Create {
            video: Input::default(),
            sound: Input::default(),
            frame_rate: None,
            mux_rate: DEFAULT_MUX_RATE,
            task: Task::default(),
            failed: None,
            made: None,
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
        self.frame_rate
    }

    pub fn mux_rate(&self) -> u32 {
        self.mux_rate
    }

    /// The highest data rate of the new file.
    pub fn bytes_per_second(&self) -> u64 {
        u64::from(self.mux_rate) * 50
    }

    /// Everything that was made or found from the old inputs is no longer true.
    fn changed(&mut self) {
        self.task.forget();
        self.failed = None;
        self.made = None;
    }

    pub fn choose_video(&mut self, path: PathBuf) {
        self.changed();
        self.video.choose(path, |data, _| {
            let facts = video_facts(&data).map_err(|e| explain(&e.into()).text)?;
            Ok(Video { data, facts })
        });
    }

    pub fn remove_video(&mut self) {
        self.changed();
        self.video.clear();
    }

    pub fn choose_sound(&mut self, path: PathBuf) {
        self.changed();
        let named_wav = path.extension().is_some_and(|e| e.eq_ignore_ascii_case("wav"));
        self.sound.choose(path, move |data, _| Sound::read(data, named_wav));
    }

    pub fn remove_sound(&mut self) {
        self.changed();
        self.sound.clear();
    }

    pub fn set_frame_rate(&mut self, rate: Option<FrameRate>) {
        if self.frame_rate != rate {
            self.changed();
            self.frame_rate = rate;
        }
    }

    pub fn set_mux_rate(&mut self, rate: u32) {
        if self.mux_rate != rate {
            self.changed();
            self.mux_rate = rate;
        }
    }

    /// Whether `output` is one of the input files, see [`Input::is_at`].
    pub fn is_input(&self, output: &Path) -> bool {
        self.video.is_at(output) || self.sound.is_at(output)
    }

    /// What is wrong with the inputs and settings, each at its place.  A file that is
    /// not chosen or still being read is no problem, see [`Self::is_ready`].
    pub fn problems(&self) -> Vec<Problem> {
        let refused = |place, text: Option<&str>| text.map(|text| Problem { place, text: text.into() });
        let mut all: Vec<Problem> = refused(Place::Video, self.video.refusal()).into_iter().collect();
        if let Some(video) = self.video.ready() {
            all.extend(video.facts.check_pictures().err().map(|e| explain(&e)));
            all.extend(video.facts.frame_rate(self.frame_rate).err().map(|e| explain(&e)));
        }
        all.extend(refused(Place::Sound, self.sound.refusal()));
        if self.mux_rate == 0 || self.mux_rate > MAX_MUX_RATE {
            all.push(explain(&CreateError::MuxRateOutOfRange(self.mux_rate)));
        }
        all.extend(self.failed.clone());
        all
    }

    /// Whether the file can be made now.
    pub fn is_ready(&self) -> bool {
        let sound = self.sound.path().is_none() || self.sound.ready().is_some();
        self.video.ready().is_some() && sound && !self.is_making() && self.problems().is_empty()
    }

    /// Make the file in memory.  Nothing is written.
    pub fn make(&mut self) {
        if !self.is_ready() {
            return;
        }
        let Some(video) = self.video.ready().cloned() else { return };
        let sound = self.sound.ready().cloned();
        let options = CreateOptions { frame_rate: self.frame_rate, mux_rate: self.mux_rate };
        self.made = None;
        self.task.start(move |_| create_pamf(&video.data, sound.as_ref().map(|s| &s.lpcm[..]), &options));
    }

    pub fn is_making(&self) -> bool {
        self.task.is_running()
    }

    /// The finished file, once, for writing.
    pub fn take_made(&mut self) -> Option<Vec<u8>> {
        self.made.take()
    }

    /// Take what the background work has finished.  Call it in every frame.
    pub fn poll(&mut self) {
        self.video.poll();
        self.sound.poll();
        match self.task.poll() {
            None => {}
            Some(Some(Ok(file))) => self.made = Some(file),
            Some(Some(Err(e))) => self.failed = Some(explain(&e)),
            Some(None) => self.failed = Some(Problem { place: Place::Video, text: "making the file has stopped".into() }),
        }
    }

    /// Whether [`Self::poll`] must be called again soon.
    pub fn is_busy(&self) -> bool {
        self.video.is_reading() || self.sound.is_reading() || self.is_making()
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
