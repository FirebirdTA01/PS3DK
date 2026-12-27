//! vag-gui: make VAG sounds in a window, with a preview of the loop.
//!
//! [`model`] holds everything the window can do, [`sound`] the opened file and
//! the checks, [`audio`] the preview and [`export`] the writing of files.  None
//! of them needs a window or a sound device; [`gui`] only draws the model.

pub mod audio;
pub mod export;
pub mod gui;
pub mod model;
pub mod sound;
