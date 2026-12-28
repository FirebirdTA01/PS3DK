//! A long mono sound is written as WAV without a second copy of its samples.
//! One test only: it watches every allocation of this program.

use std::alloc::{GlobalAlloc, Layout, System};
use std::fs;
use std::sync::atomic::{AtomicUsize, Ordering::SeqCst};

use vag_gui::audio::{Output, Playing, Source};
use vag_gui::model::{Format, Model};
use vagconv::write_wav;

/// Samples per channel.
const LEN: usize = 100_000;

struct Watch;
/// Allocations that could hold all samples of one channel.
static LARGE: AtomicUsize = AtomicUsize::new(0);

unsafe impl GlobalAlloc for Watch {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        if layout.size() >= 2 * LEN {
            LARGE.fetch_add(1, SeqCst);
        }
        System.alloc(layout)
    }
    unsafe fn dealloc(&self, at: *mut u8, layout: Layout) {
        System.dealloc(at, layout)
    }
}

#[global_allocator]
static WATCH: Watch = Watch;

struct NoDevice;
impl Output for NoDevice {
    fn start(&self, _: Source, _: u32) -> Result<Playing, String> {
        Err("no sound device".into())
    }
}

#[test]
fn a_mono_wav_takes_no_second_copy() {
    let dir = tempfile::tempdir().unwrap();
    let large = |channels: usize| {
        let (from, to) = (dir.path().join("a.wav"), dir.path().join(format!("b{channels}.wav")));
        let file = write_wav(&vec![100; channels * LEN], channels as u16, 22_050).unwrap();
        fs::write(&from, &file).unwrap();
        let mut model = Model::new(Box::new(NoDevice));
        model.open(&from);
        model.set_format(Format::Wav);
        model.set_stem(format!("b{channels}"));
        LARGE.store(0, SeqCst);
        model.export();
        let large = LARGE.load(SeqCst);
        assert_eq!(fs::read(to).unwrap(), file);
        large
    };
    assert_eq!(large(1), 1, "only the file itself");
    assert!(large(2) > 1, "both sides are put together first, and this test sees it");
}
