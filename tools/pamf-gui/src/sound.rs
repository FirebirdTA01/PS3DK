//! What the window says about the sound of a new PAMF.

pub use pamftool::Sound;

use crate::inspect::{known, Fact};

pub fn facts(sound: &Sound) -> Vec<Fact> {
    let source = if sound.from_wav { "WAV file, converted to raw LPCM" } else { "raw LPCM, taken as it is" };
    vec![
        known("Samples per channel", sound.frames().to_string()),
        known("Length", format!("{:.3} s", sound.frames() as f64 / 48_000.0)),
        known("Source", source.into()),
    ]
}
