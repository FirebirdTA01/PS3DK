//! Another sample rate against the exact sound at that rate.

use std::f64::consts::TAU;
use std::ops::Range;
use std::sync::Arc;

use sound_edit::{rated_loop, Done, EditError, Editor, LoopChange, RatedLoop, State};

const RATES: [(u32, u32); 6] = [(44_100, 48_000), (48_000, 44_100), (44_100, 22_050), (22_050, 48_000), (48_000, 8000), (44_100, 37_813)];

fn editor(channels: Vec<Vec<i16>>, rate: u32, loop_range: Option<Range<usize>>) -> Editor {
    Editor::new(State::new(Arc::new(channels), rate, loop_range))
}

fn sine(hertz: f64, rate: u32, len: usize) -> Vec<f64> {
    (0..len).map(|i| 20_000.0 * (TAU * hertz * i as f64 / f64::from(rate) + 0.3).sin()).collect()
}

fn whole(samples: &[f64]) -> Vec<i16> {
    samples.iter().map(|s| s.round() as i16).collect()
}

/// The new sound and how far it is below or beside `want`, in dB, without the ends.
fn compare(hertz: f64, (old, new): (u32, u32), want_tone: bool) -> f64 {
    let mut e = editor(vec![whole(&sine(hertz, old, 12_000))], old, None);
    e.change_rate(new, 1, true).unwrap().unwrap();
    let got = &e.state().channels[0];
    let want = if want_tone { sine(hertz, new, got.len()) } else { vec![0.0; got.len()] };
    let inner = got.len() / 4..got.len() * 3 / 4;
    let error: f64 = inner.clone().map(|i| (f64::from(got[i]) - want[i]).powi(2)).sum::<f64>() / inner.len() as f64;
    10.0 * (2e8 / error.max(1e-9)).log10()
}

#[test]
fn tones_stay_up_to_nine_tenths_of_the_lower_half_rate() {
    for rates in RATES {
        let half = f64::from(rates.0.min(rates.1)) / 2.0;
        for part in [0.01, 0.3, 0.6, 0.8, 0.88, 0.9] {
            let close = compare(part * half, rates, true);
            assert!(close >= 80.0, "{rates:?} {part}: {close:.1} dB");
        }
    }
}

#[test]
fn what_the_new_rate_cannot_hold_is_gone() {
    for (old, new) in RATES.into_iter().filter(|r| r.1 < r.0) {
        let half = f64::from(new) / 2.0;
        for part in [1.0, 1.02, 1.3, 1.9, 5.0].into_iter().filter(|part| part * half < f64::from(old) / 2.0) {
            let below = compare(part * half, (old, new), false);
            assert!(below >= 80.0, "{old} to {new}, {part}: {below:.1} dB");
        }
    }
}

#[test]
fn a_steady_value_stays_to_the_ends() {
    for (old, new) in RATES {
        for value in [1000, -1, i16::MAX, i16::MIN] {
            let mut e = editor(vec![vec![value; 500]], old, None);
            assert_eq!(e.change_rate(new, 1, false).unwrap().unwrap().clipped, 0);
            assert!(e.state().channels[0].iter().all(|&s| s == value), "{old} to {new}: {value}");
        }
    }
}

#[test]
fn length_loop_and_selection_go_with_the_rate() {
    let left: Vec<i16> = (0..4410).map(|i| (i * 37 % 9001) as i16).collect();
    let right: Vec<i16> = left.iter().map(|s| -s).collect();
    let mut e = editor(vec![left, right], 44_100, Some(441..4410));
    e.select(882..1323);
    let old = e.state().clone();
    assert_eq!(e.change_rate(48_000, 1, true).unwrap().unwrap().change, LoopChange::Kept);
    let s = e.state();
    assert_eq!((s.rate, s.len(), &s.selection), (48_000, 4800, &(960..1440)));
    assert_eq!([&s.loop_range, &s.opened_loop, &s.saved_loop], [&Some(480..4800); 3]);
    assert!(s.channels[0].iter().zip(&s.channels[1]).all(|(l, r)| i32::from(*l) == -i32::from(*r)), "both sides the same way");
    assert_eq!((s.pieces.len(), s.places.len(), &s.treated), (0, 0, &vec![0..4800]));
    let new = s.clone();
    assert_eq!((e.undo(), e.state() == &old), (Some("Sample rate"), true));
    e.redo();
    assert_eq!(*e.state(), new);
    // Rounded up: a rest of a sample is one more.
    for (len, rate, want) in [(1, 8000, 1), (11, 8000, 2), (11, 88_200, 22), (12, 44_101, 13)] {
        let mut e = editor(vec![vec![5; len]], 44_100, None);
        e.change_rate(rate, 1, false).unwrap();
        assert_eq!(e.state().len(), want, "{len} at {rate}");
    }
}

#[test]
fn a_loop_that_becomes_nothing_is_off() {
    // 100 and 102 are both sample 17 at 8000 Hz.
    let mut e = editor(vec![vec![5; 3000]], 48_000, Some(100..102));
    assert_eq!(e.change_rate(8000, 1, false), Ok(Some(Done { change: LoopChange::Removed, clipped: 0 })));
    assert_eq!((&e.state().loop_range, &e.state().opened_loop), (&None, &None));
    e.undo();
    assert_eq!(e.state().loop_range, Some(100..102));
}

#[test]
fn only_what_was_opened_is_marked() {
    let mut e = editor(vec![vec![500; 1000]], 44_100, None);
    e.select(500..500);
    e.insert_silence(100).unwrap();
    e.change_rate(22_050, 1, true).unwrap();
    // The filter reaches over all of the silence, from both sides.
    e.select(250..300);
    e.trim().unwrap();
    assert!(e.state().channels[0].iter().any(|&s| s != 0));
    assert_eq!(e.state().treated, [0..50]);
    // The middle of a longer one is made of silence alone.
    let mut e = editor(vec![vec![500; 1000]], 44_100, None);
    e.select(500..500);
    e.insert_silence(1000).unwrap();
    e.change_rate(22_050, 1, true).unwrap();
    assert_eq!(e.state().treated, [0..310, 690..1000]);
    let new = &e.state().channels[0];
    assert!(new[310..690].iter().all(|&s| s == 0) && new[251] != 0 && new[748] != 0);
}

#[test]
fn nothing_and_too_much() {
    let mut e = editor(vec![vec![5; 1000]], 44_100, None).with_max_len(1500);
    assert_eq!(e.change_rate(44_100, 1, false), Ok(None));
    assert_eq!(e.change_rate(88_200, 1, false), Err(EditError::TooLong));
    assert_eq!((e.undo_name(), e.state().rate), (None, 44_100));
    assert_eq!(editor(vec![vec![]], 44_100, None).change_rate(8000, 1, false), Ok(None));
    // A square wave gets higher between its samples.
    let square: Vec<i16> = (0..2000).map(|i| if i / 20 % 2 == 0 { 32_000 } else { -32_000 }).collect();
    let mut e = editor(vec![square], 44_100, None);
    assert!(matches!(e.change_rate(48_000, 1, false), Err(EditError::TooLoud(count)) if count > 0));
    assert_eq!(e.undo_name(), None);
    assert!(e.change_rate(48_000, 1, true).unwrap().unwrap().clipped > 0);
}

#[test]
fn a_loop_goes_to_whole_blocks() {
    let to = |range: Range<usize>, len, old, new| rated_loop(&range, len, old, new, 28);
    assert_eq!(to(560..2800, 2800, 44_100, 22_050), RatedLoop { range: Some(280..1400), exact: true });
    assert_eq!(to(280..2800, 2800, 44_100, 88_200), RatedLoop { range: Some(560..5600), exact: true });
    // 304.8 and 3047.6; the new sound has 3048 samples, so 3052 is not there.
    assert_eq!(to(280..2800, 2800, 44_100, 48_000), RatedLoop { range: Some(308..3024), exact: false });
    // Exactly between two blocks is not exact.
    assert_eq!(to(0..2828, 2828, 44_100, 22_050), RatedLoop { range: Some(0..1400), exact: false });
    assert_eq!(to(280..308, 2800, 48_000, 8000), RatedLoop { range: None, exact: false });
    // 70 to 105 is longer than a block, but the only one near both is 84.
    assert_eq!(to(56..84, 84, 8000, 10_000), RatedLoop { range: None, exact: false });
    let mut e = editor(vec![vec![5; 2800]], 44_100, Some(280..2800));
    e.change_rate(48_000, 28, false).unwrap();
    assert_eq!([&e.state().loop_range, &e.state().opened_loop, &e.state().saved_loop], [&Some(308..3024); 3]);
}

#[test]
fn the_first_sample_stays_at_the_start() {
    // One peak at 10 ms, at rates where that is a whole sample.
    for (old, new) in [(44_100, 48_000), (48_000, 44_100), (44_100, 22_100), (8000, 44_100)] {
        let mut samples = vec![0; old as usize / 10];
        samples[old as usize / 100] = 20_000;
        let mut e = editor(vec![samples], old, None);
        e.select(old as usize / 100..old as usize / 100);
        e.change_rate(new, 1, false).unwrap();
        let got = &e.state().channels[0];
        let highest = (0..got.len()).max_by_key(|&i| got[i]).unwrap();
        assert_eq!((highest, &e.state().selection), (new as usize / 100, &(highest..highest)), "{old} to {new}");
        // The filter is the same on both sides, so there is no delay.
        assert!((1..50).all(|i| (i32::from(got[highest - i]) - i32::from(got[highest + i])).abs() <= 1), "{old} to {new}");
    }
}

#[test]
fn many_places_between_two_samples_give_the_same() {
    // 44101 to 44100 has too many of them to keep the weights.
    let close = compare(5000.0, (44_100, 44_101), true);
    assert!(close >= 80.0, "{close:.1} dB");
}

#[test]
#[ignore = "takes seconds; prints the time"]
fn ten_minutes_of_stereo() {
    let side: Vec<i16> = (0..600 * 48_000_u32).map(|i| (i.wrapping_mul(2_654_435_761) >> 18) as i16).collect();
    for rate in [44_100, 22_050, 32_000] {
        let mut e = editor(vec![side.clone(), side.clone()], 48_000, None);
        let start = std::time::Instant::now();
        e.change_rate(rate, 28, true).unwrap();
        println!("48000 to {rate}: {:.1} s, {} samples per channel", start.elapsed().as_secs_f64(), e.state().len());
    }
}

#[test]
fn a_rate_for_other_samples_is_thrown_away() {
    let mut e = editor(vec![vec![5; 1000]], 44_100, None);
    let rated = |e: &Editor| e.start_rate(22_050).unwrap().unwrap().run();
    let old = rated(&e);
    // The same values, but another sound.
    let mut other = editor(vec![vec![5; 1000]], 44_100, None);
    assert_eq!((other.put_rated(old, 28, false), other.undo_name()), (Ok(None), None));
    let old = rated(&e);
    e.insert_silence(1).unwrap();
    assert_eq!((e.put_rated(old, 28, false), e.undo_name(), e.state().rate), (Ok(None), Some("Insert silence"), 44_100));
    // A selection that was made in the meantime counts.
    let new = rated(&e);
    e.select(100..200);
    assert!(e.put_rated(new, 28, false).unwrap().is_some());
    assert_eq!((e.state().rate, &e.state().selection), (22_050, &(50..100)));
}

#[test]
fn rates_that_are_too_far_apart_are_refused_first() {
    let start = |from: u32, to: u32| editor(vec![vec![5; 100]], from, None).start_rate(to).map(|r| r.is_some());
    for (from, to) in [(u32::MAX, 1000), (1000, u32::MAX), (1, 1000), (1000, 1), (0, 1000), (1000, 0), (1000, 400_001), (400_001, 1000)] {
        assert_eq!(start(from, to), Err(EditError::RateFactor { from, to }));
    }
    assert_eq!((start(384_000, 1000), start(1000, 400_000), start(400_000, 1000)), (Ok(true), Ok(true), Ok(true)));
    assert_eq!((start(0, 0), start(1, 1)), (Ok(false), Ok(false)));
    // Near enough, but 800 million samples.
    assert_eq!(editor(vec![vec![0; 2_000_000]], 480, None).start_rate(192_000).err(), Some(EditError::TooLong));
}

#[test]
fn bad_numbers_are_no_panic() {
    for (old, rate, block) in [(0, 8000, 28), (8000, 0, 28), (8000, 16_000, 0)] {
        assert_eq!(rated_loop(&(0..28), 100, old, rate, block), RatedLoop { range: None, exact: false });
    }
    let mut e = editor(vec![vec![5; 100]], 22_050, Some(0..28));
    let rated = |e: &Editor| e.start_rate(44_100).unwrap().unwrap().run();
    assert_eq!(e.change_rate(44_100, 0, false), Err(EditError::NoBlock));
    let new = rated(&e);
    assert_eq!(e.put_rated(new, 0, false), Err(EditError::NoBlock));
    // The limit is set after the start.
    let new = rated(&e);
    let mut e = e.with_max_len(150);
    assert_eq!(e.put_rated(new, 28, false), Err(EditError::TooLong));
    assert_eq!((e.undo_name(), e.state().rate, e.state().len()), (None, 22_050, 100));
}

#[test]
fn editor_rate_keeps_the_original_edges() {
    let mut e = editor(vec![vec![18003, -7000, 1300, 0, -2, 82, 31000, -30000, 735]], 44100, None);
    e.change_rate(48000, 1, true).unwrap().unwrap();
    assert_eq!(e.state().channels[0], [14709, -3126, -2587, 1640, 1995, -7762, 25489, 5634, -29049, 7133]);
}

#[test]
fn periodic_filter_rejects_aliases_and_images() {
    for (old, new, cycles, pass) in [(267, 280, 100, true), (293, 280, 123, true), (293, 280, 145, false)] {
        let x = whole(&sine(cycles as f64, old as u32, old));
        let y = sound_edit::resample_loop(&x, 1, 0..old, 0..new).unwrap();
        let reference = sine(cycles as f64, new as u32, new);
        let residual = y.iter().zip(reference).map(|(&got, want)| {
            (f64::from(got) - if pass { want } else { 0.0 }).powi(2)
        }).sum::<f64>() / new as f64;
        let db = 10.0 * (residual / 2e8).log10();
        println!("{old} -> {new}, {cycles} cycles: {db:.2} dB");
        assert!(db <= -80.0);
    }
}

#[test]
fn loop_reads_across_both_seams_but_never_the_tail() {
    let x = whole(&sine(23.0, 281, 281));
    let mut pcm = vec![1234; 101];
    pcm.extend(&x);
    pcm.extend([32767; 200]);
    let y = sound_edit::resample_loop(&pcm, 1, 101..382, 112..392).unwrap();
    let only = sound_edit::resample_loop(&x, 1, 0..281, 0..280).unwrap();
    assert_eq!(&y[112..], only);
    assert_eq!(&y[..11], &[0; 11]);
    pcm.truncate(382);
    assert_eq!(y, sound_edit::resample_loop(&pcm, 1, 101..382, 112..392).unwrap());
    let stereo = x.iter().flat_map(|&s| [s, -s]).collect::<Vec<_>>();
    let pair = sound_edit::resample_loop(&stereo, 2, 0..281, 0..280).unwrap();
    assert_eq!(pair, only.iter().flat_map(|&s| [s, -s]).collect::<Vec<_>>());
}

#[test]
fn intro_looks_into_a_short_loop_and_wraps_at_its_end() {
    // The filter extends farther than this loop. A tap from the intro
    // that would land in the tail must read a second turn of the loop.
    let mut pcm = vec![0; 12 + 29];
    pcm[12] = 30000;
    fn fit(v: &[i16]) -> Vec<i16> {
        sound_edit::resample_loop(v, 1, 12..41, 28..56).unwrap()
    }
    let without_tail = fit(&pcm);
    assert_ne!(without_tail[27], 0);
    pcm.extend([30000; 80]);
    assert_eq!(&fit(&pcm)[..28], &without_tail[..28]);
}
