//! Every edit against the same edit on a plain list, and undo of all of it.

use std::ops::Range;
use std::sync::Arc;

use sound_edit::{Clip, EditError, Editor, LoopChange, Piece, State, MAX_LEN};

fn ramp(len: usize, channels: usize) -> Vec<Vec<i16>> {
    (0..channels).map(|c| (0..len).map(|i| (i + c * 10_000) as i16).collect()).collect()
}

fn editor(len: usize, channels: usize, loop_range: Option<Range<usize>>) -> Editor {
    Editor::new(State::new(Arc::new(ramp(len, channels)), 44_100, loop_range))
}

fn left(e: &Editor) -> Vec<i16> {
    e.state().channels[0].clone()
}

#[test]
fn cut_and_paste_move_samples_in_every_channel() {
    let mut e = editor(10, 2, None);
    e.select(2..5);
    let (clip, _) = e.cut().unwrap();
    assert_eq!(clip.channels, [vec![2, 3, 4], vec![10_002, 10_003, 10_004]]);
    assert_eq!(left(&e), [0, 1, 5, 6, 7, 8, 9]);
    assert_eq!(e.state().channels[1], [10_000, 10_001, 10_005, 10_006, 10_007, 10_008, 10_009]);
    assert_eq!(e.state().selection, 2..2);
    e.select(7..7);
    e.paste(&clip).unwrap();
    assert_eq!(left(&e), [0, 1, 5, 6, 7, 8, 9, 2, 3, 4]);
    assert_eq!(e.state().selection, 7..10, "what was pasted is selected");
    // Over a selection.
    e.select(0..7);
    e.paste(&clip).unwrap();
    assert_eq!(left(&e), [2, 3, 4, 2, 3, 4]);
}

#[test]
fn delete_trim_and_silence() {
    let mut e = editor(6, 1, None);
    e.select(1..3);
    e.delete().unwrap();
    assert_eq!(left(&e), [0, 3, 4, 5]);
    e.insert_silence(2).unwrap();
    assert_eq!((left(&e), e.state().selection.clone()), (vec![0, 0, 0, 3, 4, 5], 1..3));
    e.select(3..5);
    e.trim().unwrap();
    assert_eq!((left(&e), e.state().selection.clone()), (vec![3, 4], 0..2));
}

#[test]
fn a_clip_fits_another_number_of_channels() {
    let mono = Clip { channels: vec![vec![7, 8]], rate: 44_100 };
    let stereo = Clip { channels: vec![vec![100, i16::MIN], vec![300, i16::MIN]], rate: 44_100 };
    let mut e = editor(1, 2, None);
    e.paste(&mono).unwrap();
    assert_eq!(*e.state().channels, [vec![7, 8, 0], vec![7, 8, 10_000]]);
    let mut e = editor(1, 1, None);
    e.paste(&stereo).unwrap();
    assert_eq!(left(&e), [200, i16::MIN, 0]);
}

#[test]
fn what_cannot_be_done_changes_nothing() {
    let mut e = editor(5, 1, Some(0..5));
    let before = e.state().clone();
    let other = Clip { channels: vec![vec![1]], rate: 48_000 };
    assert_eq!(e.paste(&other), Err(EditError::OtherRate { clip: 48_000, sound: 44_100 }));
    assert_eq!(e.copy(), Err(EditError::NothingSelected));
    assert_eq!(e.cut().unwrap_err(), EditError::NothingSelected);
    assert_eq!(e.delete(), Err(EditError::NothingSelected));
    assert_eq!(e.trim(), Err(EditError::NothingSelected));
    assert_eq!(e.insert_silence(usize::MAX), Err(EditError::TooLong));
    assert_eq!(e.insert_silence(MAX_LEN), Err(EditError::TooLong));
    assert_eq!(*e.state(), before);
    assert_eq!((e.undo_name(), e.undo()), (None, None));
    e.select(0..5);
    assert_eq!(e.delete(), Err(EditError::NothingLeft));
    assert_eq!(e.state().len(), 5);
    e.select(3..99);
    assert_eq!(e.state().selection, 3..5);
    e.select(50..99);
    assert_eq!(e.state().selection, 5..5);
}

/// The loop must hold the samples it held before, without the removed ones and
/// with those that were put inside.  Checked for every place of a small sound.
#[test]
fn the_loop_keeps_its_samples() {
    const NEW: i16 = -1;
    for (from, to) in (0..8usize).flat_map(|a| (a + 1..=8).map(move |b| (a, b))) {
        for (start, end) in (0..=8usize).flat_map(|a| (a..=8).map(move |b| (a, b))) {
            for added in 0..3usize {
                if end - start == 8 && added == 0 {
                    continue;
                }
                let mut e = editor(8, 1, Some(from..to));
                e.select(start..end);
                let change = e.paste(&Clip { channels: vec![vec![NEW; added]], rate: 44_100 }).unwrap();
                let what = format!("loop {from}..{to}, {added} for {start}..{end}");
                let old: Vec<i16> = (from as i16..to as i16).collect();
                let kept: Vec<i16> = old.iter().copied().filter(|&s| !(start as i16..end as i16).contains(&s)).collect();
                let now = e.state().loop_range.clone().map(|r| left(&e)[r].to_vec()).unwrap_or_default();
                assert_eq!(now.iter().copied().filter(|&s| s != NEW).collect::<Vec<_>>(), kept, "{what}");
                // New samples are in the loop only when old ones are on both sides.
                let inside = now.iter().filter(|&&s| s == NEW).count();
                assert_eq!(inside, if start > from && end < to { added } else { 0 }, "{what}");
                let expected = match () {
                    _ if kept.is_empty() => LoopChange::Removed,
                    _ if now == old => LoopChange::Kept,
                    _ => LoopChange::Changed,
                };
                // Pasting nothing inside the loop may count as a change.
                if !(added == 0 && start == end) {
                    assert_eq!(change, expected, "{what}");
                }

                if start < end {
                    let mut e = editor(8, 1, Some(from..to));
                    e.select(start..end);
                    let change = e.trim().unwrap();
                    let kept: Vec<i16> = old.iter().copied().filter(|&s| (start as i16..end as i16).contains(&s)).collect();
                    let now = e.state().loop_range.clone().map(|r| left(&e)[r].to_vec()).unwrap_or_default();
                    assert_eq!(now, kept, "trim, {what}");
                    let expected = if kept.is_empty() { LoopChange::Removed } else if kept == old { LoopChange::Kept } else { LoopChange::Changed };
                    assert_eq!(change, expected, "trim, {what}");
                }
            }
        }
    }
}

#[test]
fn undo_restores_samples_rate_channels_loop_and_selection() {
    let mut e = editor(100, 2, Some(28..84));
    // What the user sets between two steps belongs to the older one.
    e.select(10..40);
    let mut states = vec![e.state().clone()];
    e.delete().unwrap();
    states.push(e.state().clone());
    e.insert_silence(7).unwrap();
    states.push(e.state().clone());
    // Another rate and one channel, as an effect does it.
    let mono = State { selection: 1..2, ..State::new(Arc::new(vec![left(&e)]), 22_050, None) };
    e.apply("Mono", mono);
    states.push(e.state().clone());
    let names = ["Delete", "Insert silence", "Mono"];
    for n in (0..3).rev() {
        assert_eq!(e.undo_name(), Some(names[n]));
        assert_eq!(e.undo(), Some(names[n]));
        assert_eq!(*e.state(), states[n], "undo {}", names[n]);
    }
    assert_eq!(e.undo(), None);
    for n in 0..3 {
        assert_eq!(e.redo_name(), Some(names[n]));
        assert_eq!(e.redo(), Some(names[n]));
        assert_eq!(*e.state(), states[n + 1], "redo {}", names[n]);
    }
    assert_eq!(e.redo(), None);
    // A new step ends the redo.
    e.undo();
    e.select(0..1);
    e.delete().unwrap();
    assert_eq!((e.redo_name(), e.undo_name()), (None, Some("Delete")));
}

#[test]
fn old_steps_are_forgotten_before_the_memory_is_full() {
    // Each state has about 200 bytes.
    let mut e = editor(100, 1, None).with_undo_limit(500);
    for _ in 0..5 {
        e.select(0..1);
        e.delete().unwrap();
    }
    let mut steps = 0;
    while e.undo().is_some() {
        steps += 1;
    }
    assert_eq!((steps, e.state().len()), (2, 97));
    let mut e = editor(100, 1, None).with_undo_limit(0);
    e.select(0..1);
    e.delete().unwrap();
    assert!(e.undo().is_some(), "the last step can always be undone");
}

#[test]
fn the_longest_sound_is_allowed_and_one_more_sample_is_not() {
    let clip = |len| Clip { channels: vec![vec![1; len]], rate: 44_100 };
    // At the cursor, and in the place of a selection.
    for (selection, fits) in [(2..2, 4), (1..4, 7)] {
        let start = || {
            let mut e = editor(6, 2, None).with_max_len(10);
            e.select(selection.clone());
            e
        };
        let (mut a, mut b) = (start(), start());
        assert_eq!((a.insert_silence(fits + 1), b.paste(&clip(fits + 1))), (Err(EditError::TooLong), Err(EditError::TooLong)));
        assert_eq!((a.state(), a.undo_name()), (start().state(), None));
        a.insert_silence(fits).unwrap();
        b.paste(&clip(fits)).unwrap();
        assert_eq!((a.state().len(), b.state().len()), (10, 10));
    }
}

#[test]
fn trimming_everything_is_no_step() {
    let mut e = editor(10, 2, Some(2..8));
    e.select(0..1);
    e.delete().unwrap();
    e.undo();
    e.select(0..10);
    let before = e.state().clone();
    assert_eq!(e.trim(), Ok(LoopChange::Kept));
    assert!(*e.state() == before && Arc::ptr_eq(&e.state().channels, &before.channels), "the same samples, not a copy");
    assert_eq!((e.undo_name(), e.redo_name()), (None, Some("Delete")));
}

#[test]
fn a_clip_that_is_no_sound_is_refused() {
    let mut e = editor(5, 2, None);
    let before = e.state().clone();
    for channels in [vec![], vec![vec![1, 2], vec![3]], vec![vec![], vec![3]]] {
        assert_eq!(e.paste(&Clip { channels, rate: 44_100 }), Err(EditError::BadClip));
    }
    assert_eq!((e.state(), e.undo_name()), (&before, None));
}

#[test]
fn the_opened_and_the_saved_loop_move_like_the_loop() {
    let same = |e: &Editor| {
        let s = e.state();
        (s.loop_range == s.opened_loop, s.loop_range == s.saved_loop)
    };
    let mut e = editor(100, 1, Some(20..60));
    e.select(0..5);
    e.delete().unwrap();
    assert_eq!((same(&e), e.state().loop_range.clone()), ((true, true), Some(15..55)));
    e.select(10..80);
    e.trim().unwrap();
    assert_eq!((same(&e), e.state().loop_range.clone()), ((true, true), Some(5..45)));
    e.set_loop(Some(10..40));
    assert_eq!(same(&e), (false, false));
    e.mark_saved(Some(10..40));
    assert_eq!(same(&e), (false, true));
    e.select(0..5);
    e.delete().unwrap();
    assert_eq!((same(&e), e.state().loop_range.clone()), ((false, true), Some(5..35)));
    // Saved again: the older step is not what is in the file any more.
    e.mark_saved(Some(5..35));
    e.undo();
    assert_eq!((same(&e), e.state().loop_range.clone()), ((false, false), Some(10..40)));
    e.redo();
    assert_eq!(same(&e), (false, true));
}

#[test]
fn the_pieces_are_the_samples_of_the_opened_sound() {
    let mut e = Editor::new(State::new(Arc::new(vec![(1..=5000).collect()]), 44_100, None));
    let mut x = 1u32;
    let mut random = |below: usize| {
        x = x.wrapping_mul(1_103_515_245).wrapping_add(12_345);
        (x >> 16) as usize % below
    };
    for n in 0..300 {
        let (a, b) = (random(e.state().len() + 1), random(60));
        e.select(a..a + b);
        // What cannot be done changes nothing.
        let _ = match n % 7 {
            0 | 1 => e.delete(),
            2..=4 => e.insert_silence(random(50)),
            5 => {
                e.undo();
                continue;
            }
            _ => {
                let len = e.state().len();
                e.select(random(5)..len - random(5));
                e.trim()
            }
        };
        // Silence is 0 and no sample of the opened sound is.
        let mut expected: Vec<Piece> = vec![];
        for (at, &sample) in e.state().channels[0].iter().enumerate().filter(|(_, s)| **s != 0) {
            let from = sample as usize - 1;
            match expected.last_mut() {
                Some(p) if p.at + p.len == at && p.from + p.len == from => p.len += 1,
                _ => expected.push(Piece { at, from, len: 1 }),
            }
        }
        assert_eq!(e.state().pieces, expected, "step {n}");
    }
    assert!(e.state().pieces.len() > 5);
    // What has split a piece is taken out again.
    let mut e = editor(2800, 1, None);
    e.select(100..100);
    e.insert_silence(5).unwrap();
    assert_eq!(e.state().pieces.len(), 2);
    e.delete().unwrap();
    assert_eq!(e.state().pieces, [Piece { at: 0, from: 0, len: 2800 }]);
}

#[test]
fn blocks_are_shifted_only_when_samples_leave_their_grid() {
    let mut e = editor(2800, 1, None);
    let mut step = |range: Range<usize>, act: &dyn Fn(&mut Editor)| {
        e.select(range);
        act(&mut e);
        e.state().shifted(28)
    };
    let delete = |e: &mut Editor| { e.delete().unwrap(); };
    let undo = |e: &mut Editor| { e.undo().unwrap(); };
    let silence = |n| move |e: &mut Editor| { e.insert_silence(n).unwrap(); };
    assert!(!step(0..0, &|_| ()));
    assert!(!step(280..560, &delete));
    assert!(step(280..565, &delete));
    assert!(!step(0..0, &undo));
    assert!(step(0..0, &|e| { e.redo().unwrap(); }));
    // Put right by hand: 285 samples are missing, 5 of them to the next block.
    assert!(!step(280..280, &silence(5)));
    assert!(step(28..28, &silence(1)));
    step(0..0, &undo);
    // Nothing of a whole block follows, or the cut is inside one block.
    assert!(!step(2200..2235, &delete));
    step(0..0, &undo);
    assert!(!step(2230..2235, &delete));
    step(0..0, &undo);
    assert!(!step(57..60, &silence(3)));
    assert!(step(5..2000, &|e| { e.trim().unwrap(); }));
    step(0..0, &undo);
    assert!(!step(28..2005, &|e| { e.trim().unwrap(); }));
}

#[test]
fn a_shift_can_end_before_a_place() {
    let mut e = editor(2800, 1, None);
    e.select(28..29);
    e.delete().unwrap();
    e.select(559..559);
    e.insert_silence(1).unwrap();
    assert!(e.state().shifted(28) && e.state().shifted_from(28, 500));
    assert!(!e.state().shifted_from(28, 560) && !e.state().shifted_from(28, 2800));
}
