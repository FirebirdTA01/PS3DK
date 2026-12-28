//! What is refused must not take memory first.  One test only: it watches every
//! allocation of this program.

use std::alloc::{GlobalAlloc, Layout, System};
use std::sync::atomic::{AtomicUsize, Ordering::SeqCst};
use std::sync::Arc;

use sound_edit::{Clip, EditError, Editor, State, MAX_LEN};

struct Watch;
static LARGEST: AtomicUsize = AtomicUsize::new(0);

unsafe impl GlobalAlloc for Watch {
    unsafe fn alloc(&self, layout: Layout) -> *mut u8 {
        LARGEST.fetch_max(layout.size(), SeqCst);
        System.alloc(layout)
    }
    unsafe fn alloc_zeroed(&self, layout: Layout) -> *mut u8 {
        LARGEST.fetch_max(layout.size(), SeqCst);
        // A fault in the program must fail the test, not fill the memory.
        if layout.size() > 1 << 24 {
            return std::ptr::null_mut();
        }
        System.alloc_zeroed(layout)
    }
    unsafe fn dealloc(&self, at: *mut u8, layout: Layout) {
        System.dealloc(at, layout)
    }
}

#[global_allocator]
static WATCH: Watch = Watch;

#[test]
fn a_refused_edit_takes_no_memory_first() {
    let sound = State { channels: Arc::new(vec![vec![0; 10]; 2]), rate: 44_100, loop_range: None, selection: 0..0 };
    let mut e = Editor::new(sound).with_max_len(1000);
    let clips = [1, 2].map(|channels| Clip { channels: vec![vec![1; 100_000]; channels], rate: 44_100 });
    LARGEST.store(0, SeqCst);
    let results = [e.insert_silence(100_000), e.paste(&clips[0]), e.paste(&clips[1])];
    let largest = LARGEST.load(SeqCst);
    assert_eq!(results, [(); 3].map(|_| Err(EditError::TooLong)));
    assert!(largest < 10_000, "{largest} bytes at once");
    // Only now those that would end the program instead of the test.
    assert_eq!([e.insert_silence(MAX_LEN), e.insert_silence(usize::MAX)], [(); 2].map(|_| Err(EditError::TooLong)));
}
