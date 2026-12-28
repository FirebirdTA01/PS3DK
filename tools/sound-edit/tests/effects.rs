//! Every effect against known values and a plain second version.

use std::ops::Range;
use std::sync::Arc;

use sound_edit::{clips, level, longest_crossfade, loudest_volume, Done, EditError, Editor, Effect, LoopChange, Piece, State};

const ALL: [Effect; 8] = [Effect::Volume(-7.3), Effect::Normalize(-1.0), Effect::FadeIn, Effect::FadeOut, Effect::Reverse, Effect::Mute, Effect::RemoveOffset, Effect::Invert];

fn editor(channels: Vec<Vec<i16>>, loop_range: Option<Range<usize>>) -> Editor {
    Editor::new(State::new(Arc::new(channels), 44_100, loop_range))
}

/// Two sides that differ, with an offset, and no value above 12000.
fn sound(len: usize) -> Vec<Vec<i16>> {
    let side = |a: usize, b: i32| (0..len).map(|i| ((i * a % 20_011) as i32 - 9000 + b) as i16).collect();
    vec![side(7919, 700), side(5003, -500)]
}

/// The effect alone on one mono sound.
fn on(samples: &[i16], effect: Effect) -> Vec<i16> {
    let mut e = editor(vec![samples.to_vec()], None);
    e.apply_effect(effect, true).unwrap();
    e.state().channels[0].clone()
}

/// The same without a function of the library, for one side.
fn plain(effect: Effect, part: &[i16], loudest: i32) -> Vec<i16> {
    let n = part.len();
    let near = |v: f64| (v.abs() + 0.5).floor().copysign(v).clamp(-32768.0, 32767.0) as i16;
    let mut new = Vec::new();
    for (i, &s) in part.iter().enumerate() {
        let s = f64::from(s);
        new.push(match effect {
            Effect::Volume(db) => near(s * (db / 20.0 * std::f64::consts::LN_10).exp()),
            Effect::Normalize(_) => near(s * 29_204.0 / f64::from(loudest)),
            Effect::FadeIn => near(s * i as f64 / n as f64),
            Effect::FadeOut => near(s * (n - 1 - i) as f64 / n as f64),
            Effect::Reverse => part[n - 1 - i],
            Effect::Mute => 0,
            Effect::RemoveOffset => {
                let mut sum = 0.0;
                part.iter().for_each(|&s| sum += f64::from(s));
                (s - f64::from(near(sum / n as f64))) as i16
            }
            Effect::Invert => near(-s),
        });
    }
    new
}

#[test]
fn every_effect_changes_the_selection_only_and_undo_is_exact() {
    let old = sound(3001);
    for effect in ALL {
        // Nothing selected means everything.
        for (selected, part) in [(500..1501, 500..1501), (700..700, 0..3001)] {
            let mut e = editor(old.clone(), None);
            e.select(selected.clone());
            let done = e.apply_effect(effect, false).unwrap().unwrap();
            assert_eq!(done, Done { change: LoopChange::Kept, clipped: 0 }, "{effect}");
            let loudest = old.iter().flat_map(|c| &c[part.clone()]).map(|&s| i32::from(s).abs()).max().unwrap();
            for (old, new) in old.iter().zip(e.state().channels.iter()) {
                assert_eq!(new[part.clone()], plain(effect, &old[part.clone()], loudest), "{effect}");
                assert_eq!((&new[..part.start], &new[part.end..]), (&old[..part.start], &old[part.end..]), "{effect}");
            }
            let new = e.state().clone();
            assert_eq!(new.selection, selected);
            assert_eq!(e.undo(), Some(effect.name()));
            assert_eq!(*e.state().channels, old, "{effect}");
            e.redo();
            assert_eq!(*e.state(), new, "{effect}");
        }
    }
}

#[test]
fn volume_rounds_to_the_nearest_and_limits() {
    // The second of two samples gets exactly one half.
    for (old, new) in [(3, 2), (-3, -2), (5, 3), (-5, -3), (1, 1), (4, 2)] {
        assert_eq!(on(&[9, old], Effect::FadeIn), [0, new], "halves away from zero");
    }
    assert_eq!(on(&[1000, -1000, 7, 0], Effect::Volume(-3.0)), [708, -708, 5, 0]);
    let double = 20.0 * 2f64.log10();
    assert_eq!(on(&[100, -100, 16_383, 16_384, -16_384, -16_385], Effect::Volume(double)), [200, -200, 32_766, 32_767, -32_768, -32_768]);
}

#[test]
fn too_loud_is_refused_until_it_is_allowed() {
    let mut e = editor(vec![vec![16_384, -16_384, -16_385, 5]], None);
    let double = Effect::Volume(20.0 * 2f64.log10());
    let old = e.state().clone();
    assert_eq!(e.apply_effect(double, false), Err(EditError::TooLoud(2)));
    assert_eq!((e.state(), e.undo_name()), (&old, None));
    assert_eq!(e.apply_effect(double, true), Ok(Some(Done { change: LoopChange::Kept, clipped: 2 })));
    // An offset can push the other side over the edge.
    let mut e = editor(vec![vec![32_767, -30_000, -30_000]], None);
    assert_eq!(e.apply_effect(Effect::RemoveOffset, false), Err(EditError::TooLoud(1)));
    // Not a cut: it is the only value without an opposite.
    let mut e = editor(vec![vec![i16::MIN, i16::MAX]], None);
    assert_eq!(e.apply_effect(Effect::Invert, false).unwrap().unwrap().clipped, 0);
    assert_eq!(e.state().channels[0], [i16::MAX, -i16::MAX]);
}

#[test]
fn the_volume_that_just_fits() {
    assert_eq!((level(0, 0), loudest_volume(0, 0)), (None, None), "silence");
    assert_eq!(level(i16::MIN, 5), Some(0.0));
    assert!((level(-100, 16_384).unwrap() + 6.0206).abs() < 0.001);
    for (low, high) in [(-1, 0), (0, 1), (-3000, 200), (-200, 3000), (-16_384, 16_384), (-32_768, 0), (0, 32_767), (5, 9000), (-9000, -5), (0, 32_392), (-32_393, 0)] {
        let db = loudest_volume(low, high).unwrap();
        assert!(!clips(low, high, db), "{low} {high} {db}");
        assert!(db == 24.0 || clips(low, high, (db * 10.0 + 1.0).round() / 10.0), "{low} {high} {db}: the next tenth");
        let mut e = editor(vec![vec![low, high]], None);
        assert!(e.apply_effect(Effect::Volume(db), false).is_ok(), "{low} {high} {db}");
    }
}

#[test]
fn normalizing_keeps_the_balance() {
    let mut e = editor(vec![vec![1000, -500], vec![100, -2000]], None);
    e.apply_effect(Effect::Normalize(0.0), false).unwrap();
    assert_eq!(*e.state().channels, [vec![16_384, -8192], vec![1638, -32_767]]);
    let mut e = editor(sound(3000), None);
    e.apply_effect(Effect::Normalize(-1.0), false).unwrap();
    let loudest = e.state().channels.iter().flatten().map(|s| s.unsigned_abs()).max();
    assert_eq!(loudest, Some(29_204), "-1 dB of 32767");
    assert_eq!(e.apply_effect(Effect::Normalize(-1.0), false), Ok(None), "it is there already");
}

#[test]
fn fades_meet_the_sound_without_a_jump() {
    let faded = on(&[10_000; 100], Effect::FadeIn);
    assert_eq!((faded[0], faded[1], faded[99]), (0, 100, 9900), "the next sample has the full 10000");
    let old = &sound(501)[0];
    let mut mirror: Vec<i16> = old.iter().rev().copied().collect();
    mirror = on(&mirror, Effect::FadeIn);
    mirror.reverse();
    assert_eq!(on(old, Effect::FadeOut), mirror);
}

#[test]
fn some_effects_twice_give_the_sound_back() {
    for len in [2, 3, 500, 501] {
        let old = sound(len).remove(0);
        for effect in [Effect::Reverse, Effect::Invert] {
            let once = on(&old, effect);
            assert!(once != old && on(&once, effect) == old, "{effect} {len}");
        }
    }
}

#[test]
fn an_offset_goes_and_the_shape_stays() {
    let old = sound(3001);
    let mut e = editor(old.clone(), None);
    e.apply_effect(Effect::RemoveOffset, false).unwrap();
    for (old, new) in old.iter().zip(e.state().channels.iter()) {
        let by = old[0] - new[0];
        assert!(by != 0 && old.iter().zip(new).all(|(a, b)| a - b == by));
        let mean = new.iter().map(|&s| f64::from(s)).sum::<f64>() / new.len() as f64;
        assert!(mean.abs() <= 0.5, "{mean}");
    }
}

#[test]
fn an_effect_that_changes_nothing_is_no_step() {
    let nothing: [(&[i16], Effect); 8] = [
        (&[5, -7, 9], Effect::Volume(0.0)),
        (&[0, 0, 0], Effect::Volume(20.0)),
        (&[0, 0, 0], Effect::Normalize(-1.0)),
        (&[5], Effect::Reverse),
        (&[4, 5, 4], Effect::Reverse),
        (&[0, 0], Effect::Mute),
        (&[-5, 5], Effect::RemoveOffset),
        (&[0], Effect::Invert),
    ];
    for (samples, effect) in nothing {
        let mut e = editor(vec![samples.to_vec()], None);
        let old = e.state().clone();
        assert_eq!(e.apply_effect(effect, false), Ok(None), "{effect}");
        assert!(Arc::ptr_eq(&old.channels, &e.state().channels) && e.undo_name().is_none(), "{effect}");
    }
}

#[test]
fn the_loop_stays_in_its_place() {
    let mut e = editor(sound(3000), Some(1000..2000));
    for (part, change) in [(0..1000, LoopChange::Kept), (2000..3000, LoopChange::Kept), (1999..2500, LoopChange::Changed), (0..0, LoopChange::Changed)] {
        e.select(part);
        assert_eq!(e.apply_effect(Effect::Invert, false).unwrap().unwrap().change, change);
        let s = e.state();
        assert_eq!([&s.loop_range, &s.opened_loop, &s.saved_loop], [&Some(1000..2000); 3]);
    }
}

#[test]
fn changed_samples_of_the_opened_sound_are_known() {
    let mut e = editor(vec![vec![1000; 2800]], None);
    let mut act = |part: Range<usize>, act: &dyn Fn(&mut Editor)| {
        e.select(part);
        act(&mut e);
        let s = e.state();
        (s.treated.clone(), s.pieces.iter().map(|p| p.at..p.at + p.len).collect::<Vec<_>>(), s.shifted(28))
    };
    let invert = |e: &mut Editor| assert!(e.apply_effect(Effect::Invert, false).unwrap().is_some());
    let mute = |e: &mut Editor| assert!(e.apply_effect(Effect::Mute, false).unwrap().is_some());
    let undo = |e: &mut Editor| assert!(e.undo().is_some());
    let delete = |e: &mut Editor| assert!(e.delete().is_ok());
    assert_eq!(act(280..560, &invert), (vec![280..560], vec![0..280, 560..2800], false));
    assert_eq!(act(560..840, &invert), (vec![280..840], vec![0..280, 840..2800], false));
    // Silence is not compressed twice.
    assert_eq!(act(420..448, &mute), (vec![280..420, 448..840], vec![0..280, 840..2800], false));
    // The places move with other edits, and go with their samples.
    assert_eq!(act(0..28, &delete), (vec![252..392, 420..812], vec![0..252, 812..2772], false));
    assert_eq!(act(0..0, &undo).0, [280..420, 448..840]);
    assert_eq!(act(400..2800, &delete).0, vec![280..400]);
    act(0..0, &undo);
    assert_eq!(act(300..500, &|e| assert!(e.trim().is_ok())).0, [0..120, 148..200]);
    act(0..0, &undo);
    assert_eq!(act(200..900, &delete), (vec![], vec![0..200, 200..2100], false));
    act(0..0, &undo);
    // What was put in is not of the opened sound.
    act(1400..1400, &|e| assert!(e.insert_silence(28).is_ok()));
    assert_eq!(act(1386..1442, &invert).0, [280..420, 448..840, 1386..1400, 1428..1442]);
    // Silence that is not in the middle: only Reverse moves the places.
    let mut e = editor(vec![(1..=56).collect()], None);
    e.select(10..30);
    mute(&mut e);
    e.select(0..0);
    for effect in ALL.into_iter().filter(|e| ![Effect::Mute, Effect::Reverse].contains(e)) {
        assert!(e.apply_effect(effect, true).unwrap().is_some());
        let treated = &e.state().treated;
        // An offset gives the silence a value, but it is still not of the opened sound.
        assert!(treated.first().is_some_and(|r| r.end == 10) && treated[1..] == [30..treated[1].end] && treated[1].end >= 55, "{effect} {treated:?}");
        e.undo();
    }
}

#[test]
fn an_offset_that_clips_one_channel_changes_neither() {
    // The left mean is negative, so its highest sample would go over the edge.
    let old = vec![vec![32_767, -30_000, -30_000], vec![300, 100, 200]];
    let mut e = editor(old.clone(), None);
    assert_eq!(e.apply_effect(Effect::RemoveOffset, false), Err(EditError::TooLoud(1)));
    assert_eq!((&*e.state().channels, e.undo_name()), (&old, None));
    assert_eq!(e.apply_effect(Effect::RemoveOffset, true).unwrap().unwrap().clipped, 1);
    assert_eq!(*e.state().channels, [vec![32_767, -20_922, -20_922], vec![100, -100, 0]]);
}

#[test]
fn an_effect_after_an_undo_drops_the_redo_steps() {
    let mut e = editor(sound(3000), None);
    e.apply_effect(Effect::Invert, false).unwrap();
    e.apply_effect(Effect::Reverse, false).unwrap();
    e.undo();
    e.undo();
    // Without a change there is no step, and the old ones stay.
    e.apply_effect(Effect::Volume(0.0), false).unwrap();
    assert_eq!(e.redo_name(), Some("Invert"));
    e.apply_effect(Effect::FadeIn, false).unwrap();
    assert_eq!((e.undo_name(), e.redo_name()), (Some("Fade in"), None));
}

#[test]
fn the_loudest_volume_counts_the_rounding() {
    // 32392 becomes 32767.08 with 0.1 dB more, which is still 32767.
    assert_eq!((loudest_volume(0, 32_392), loudest_volume(-32_393, 0)), (Some(0.1), Some(0.1)));
    // Every peak, on both sides.
    for peak in (1..=32_767).step_by(7) {
        for (low, high) in [(0, peak), (-peak, 0)] {
            let db = loudest_volume(low, high).unwrap();
            assert!(!clips(low, high, db) && (db == 24.0 || clips(low, high, (db * 10.0 + 1.0).round() / 10.0)), "{low} {high} {db}");
        }
    }
}

#[test]
fn an_offset_is_removed_once() {
    // The mean is at most one half: nothing to do, also when it would clip.
    for old in [vec![0, 1], vec![-1, 0], vec![i16::MIN, i16::MAX], vec![5, -5, 1, 0]] {
        let mut e = editor(vec![old], None);
        assert_eq!((e.apply_effect(Effect::RemoveOffset, false), e.undo_name()), (Ok(None), None));
    }
    for (old, new) in [([1, 2], [0, 1]), ([-1, -2], [0, -1]), ([10, 11], [0, 1]), ([-10, -11], [0, -1]), ([3, 3], [0, 0])] {
        let mut e = editor(vec![old.to_vec()], None);
        assert!(e.apply_effect(Effect::RemoveOffset, false).unwrap().is_some());
        assert_eq!(e.state().channels[0], new);
        assert_eq!(e.apply_effect(Effect::RemoveOffset, false), Ok(None), "the second time");
        assert_eq!((e.undo(), e.undo()), (Some("Remove DC offset"), None));
    }
}

#[test]
fn reversed_samples_are_known_at_their_new_place() {
    let trimmed = |e: &mut Editor, part: Range<usize>| {
        e.select(part);
        e.trim().unwrap();
        let treated = e.state().treated.clone();
        e.undo();
        treated
    };
    let samples: Vec<i16> = (1..=56).collect();
    let mut e = editor(vec![samples.clone()], None);
    e.select(28..56);
    e.apply_effect(Effect::Mute, false).unwrap();
    e.select(0..0);
    e.apply_effect(Effect::Reverse, false).unwrap();
    assert_eq!(e.state().treated, vec![28..56]);
    assert_eq!((trimmed(&mut e, 0..28), trimmed(&mut e, 28..56)), (vec![], vec![0..28]), "silence, then the sound");
    e.undo();
    assert_eq!((e.undo_name(), &e.state().treated), (Some("Mute"), &vec![]));
    e.redo();
    assert_eq!(e.state().treated, vec![28..56]);
    // Again, now with samples that an effect had changed before.
    e.select(0..0);
    e.apply_effect(Effect::Reverse, false).unwrap();
    assert_eq!(e.state().treated, vec![0..28]);
    // In a part of the sound: only what is in it.
    let mut e = editor(vec![samples], None);
    e.select(10..20);
    e.apply_effect(Effect::Mute, false).unwrap();
    e.select(0..5);
    e.apply_effect(Effect::Invert, false).unwrap();
    e.select(3..23);
    e.apply_effect(Effect::Reverse, false).unwrap();
    // 3..5 inverted, 5..10 and 20..23 opened, 10..20 silent, mirrored in 3..23.
    assert_eq!(e.state().treated, vec![0..6, 16..23]);
}

#[test]
fn an_effect_takes_a_sample_but_not_its_place() {
    let mut e = editor(sound(2800), None);
    for effect in ALL {
        e.select(280..560);
        e.apply_effect(effect, true).unwrap();
        assert_eq!(e.state().places, [Piece { at: 0, from: 0, len: 2800 }], "{effect}");
        assert!(e.state().pieces.iter().all(|p| p.at + p.len <= 281 || p.at >= 559), "{effect}");
    }
    // The places go with other edits.
    e.select(100..300);
    e.delete().unwrap();
    assert_eq!(e.state().places, [Piece { at: 0, from: 0, len: 100 }, Piece { at: 100, from: 300, len: 2500 }]);
    e.select(50..150);
    e.trim().unwrap();
    assert_eq!(e.state().places, [Piece { at: 0, from: 50, len: 50 }, Piece { at: 50, from: 300, len: 50 }]);
}

#[test]
fn a_ratio_is_not_rounded_before_the_sample() {
    // Seven tenths of 45 are 31.5; with 0.7 first it is a little less.
    for sign in [1, -1] {
        assert_eq!(on(&[45 * sign; 10], Effect::FadeIn)[7], 32 * sign);
        assert_eq!(on(&[45 * sign; 10], Effect::FadeOut)[2], 32 * sign);
        assert_eq!(on(&[98 * sign, 21 * sign], Effect::Normalize(0.0)), [32_767 * sign, 7022 * sign]);
    }
}

#[test]
fn an_offset_that_clips_can_leave_another_one() {
    // Not promised: what is cut off moves the mean.
    let mut e = editor(vec![vec![32_767, -30_000, -30_000]], None);
    assert_eq!(e.apply_effect(Effect::RemoveOffset, true).unwrap().unwrap().clipped, 1);
    assert!(e.apply_effect(Effect::RemoveOffset, true).unwrap().is_some());
}

#[test]
fn an_empty_sound_has_nothing_to_change() {
    for channels in [1, 2] {
        for effect in ALL {
            let mut e = editor(vec![vec![]; channels], None);
            assert_eq!((e.apply_effect(effect, false), e.undo_name()), (Ok(None), None), "{effect}");
        }
    }
}

#[test]
fn silence_has_no_mark_where_a_fade_was_zero_already() {
    for fade in [Effect::FadeIn, Effect::FadeOut] {
        let mut e = editor(vec![vec![1000; 56]], None);
        e.apply_effect(fade, false).unwrap();
        assert_eq!(e.state().treated, vec![0..56]);
        // A part: the marks outside of it stay.
        e.select(0..20);
        e.apply_effect(Effect::Mute, false).unwrap();
        assert_eq!(e.state().treated, vec![20..56], "{fade}");
        e.undo();
        e.select(0..0);
        e.apply_effect(Effect::Mute, false).unwrap();
        assert_eq!(e.state().treated, vec![], "{fade}");
        assert_eq!(e.state().places, [Piece { at: 0, from: 0, len: 56 }]);
        e.undo();
        assert_eq!(e.state().treated, vec![0..56], "{fade}");
        e.redo();
        assert_eq!(e.state().treated, vec![], "{fade}");
    }
}

#[test]
fn a_crossfade_ends_with_the_sample_before_the_start() {
    let old = sound(3000);
    for (start, end, count) in [(1000, 2000, 100), (1000, 2000, 1000), (100, 2000, 100), (1000, 3000, 1), (500, 700, 200)] {
        let mut e = editor(old.clone(), Some(start..end));
        e.select(7..9);
        assert_eq!(e.crossfade_loop(count), Ok(Some(LoopChange::Changed)));
        for (old, new) in old.iter().zip(e.state().channels.iter()) {
            assert_eq!((&new[..end - count], &new[end..]), (&old[..end - count], &old[end..]), "only the end of the loop");
            assert_eq!(new[end - 1], old[start - 1]);
            for i in 0..count {
                let part = (i + 1) as f64 / count as f64;
                let want = f64::from(old[end - count + i]) * (1.0 - part) + f64::from(old[start - count + i]) * part;
                assert!((f64::from(new[end - count + i]) - want).abs() < 0.5001, "{i} of {count}");
            }
        }
        assert_eq!((&e.state().loop_range, &e.state().selection), (&Some(start..end), &(7..9)));
        assert_eq!((e.undo(), &*e.state().channels), (Some("Crossfade"), &old));
    }
}

#[test]
fn a_crossfade_needs_room_and_a_loop() {
    let mut e = editor(sound(3000), None);
    assert_eq!(e.crossfade_loop(10), Err(EditError::NoLoop));
    for (range, most) in [(0..2000, 0), (50..2000, 50), (1000..1200, 200)] {
        e.set_loop(Some(range.clone()));
        assert_eq!(longest_crossfade(&range), most);
        for count in [0, most + 1] {
            assert_eq!(e.crossfade_loop(count), Err(EditError::CrossfadeLength { count, most }));
        }
    }
    assert_eq!(e.undo_name(), None);
    let mut e = editor(vec![vec![5; 3000]], Some(1000..2000));
    assert_eq!((e.crossfade_loop(100), e.undo_name()), (Ok(None), None), "the same samples");
}

#[test]
fn a_crossfade_knows_both_places_it_is_made_of() {
    let marks = |mute: Range<usize>| {
        let mut e = editor(vec![(1..=3000).collect()], Some(1000..2000));
        e.select(mute);
        e.apply_effect(Effect::Mute, false).unwrap();
        e.crossfade_loop(100).unwrap();
        assert_eq!(e.state().places, [Piece { at: 0, from: 0, len: 3000 }]);
        e.state().treated.clone()
    };
    assert_eq!(marks(0..10), [1900..2000]);
    assert_eq!(marks(1900..2000), [1900..2000], "the sound before the start");
    assert_eq!(marks(900..1000), [1900..1999], "the sound at the end, which the last sample does not have");
}

#[test]
fn mono_is_the_middle_of_both() {
    let mut e = editor(vec![vec![100, -100, 32_767, -32_768], vec![300, -300, 32_767, -32_768]], Some(1..3));
    e.select(1..2);
    assert_eq!(e.to_mono(), Some(LoopChange::Kept));
    assert_eq!(*e.state().channels, [vec![200, -200, 32_767, -32_768]]);
    assert_eq!((&e.state().loop_range, &e.state().selection), (&Some(1..3), &(1..2)));
    assert_eq!((e.state().pieces.len(), e.state().places.len()), (0, 1));
    assert_eq!((e.to_mono(), e.undo_name()), (None, Some("Stereo to mono")), "one channel stays one");
    e.undo();
    assert_eq!(e.state().channels.len(), 2);
}

#[test]
fn a_crossfade_leaves_a_loop_that_fits_as_it_is() {
    // The loop holds 41 whole waves on the left and 23 on the right.
    let wave = |waves: f64| -> Vec<i16> { (0..3000).map(|i| (12_000.0 * (f64::from(i) * waves * std::f64::consts::TAU / 2000.0).sin()).round() as i16).collect() };
    let old = vec![wave(41.0), wave(23.0)];
    let mut e = editor(old.clone(), Some(900..2900));
    e.crossfade_loop(900).unwrap();
    for (old, new) in old.iter().zip(e.state().channels.iter()) {
        assert!(old.iter().zip(new).all(|(a, b)| (a - b).abs() <= 1), "not quieter in the middle of the fade");
    }
}

#[test]
fn a_second_crossfade_goes_further_in_the_same_place() {
    let old = sound(3000);
    let mut e = editor(old.clone(), Some(1000..2000));
    e.crossfade_loop(100).unwrap();
    let once = e.state().clone();
    assert_eq!(e.crossfade_loop(100), Ok(Some(LoopChange::Changed)));
    let twice = e.state().clone();
    for c in 0..2 {
        let (once, twice) = (&once.channels[c], &twice.channels[c]);
        assert_eq!((&once[..1900], &once[1999..]), (&twice[..1900], &twice[1999..]));
        for i in 1900..1999 {
            let far = |s: &[i16]| (i32::from(s[i]) - i32::from(old[c][i - 1000])).abs();
            assert!(far(twice) <= far(once) + 1, "{i}");
        }
    }
    e.undo();
    assert_eq!(*e.state(), once);
    e.undo();
    assert_eq!(*e.state().channels, old);
    e.redo();
    e.redo();
    assert_eq!(*e.state(), twice);
}

#[test]
fn opposite_sides_are_silent_in_mono() {
    let left = sound(500).remove(0);
    let right = left.iter().map(|s| -s).collect();
    let mut e = editor(vec![left, right], None);
    e.to_mono();
    assert_eq!(*e.state().channels, [vec![0; 500]]);
}

#[test]
fn a_crossfade_of_one_sample_is_a_copy() {
    for (mute, treated) in [(0..28, vec![]), (28..56, vec![55..56])] {
        let mut e = editor(vec![vec![1000; 56]], Some(28..56));
        e.select(mute);
        e.apply_effect(Effect::Mute, false).unwrap();
        let before = e.state().channels[0][27];
        assert_eq!(e.crossfade_loop(1), Ok(Some(LoopChange::Changed)));
        assert_eq!((e.state().channels[0][55], &e.state().treated), (before, &treated));
        assert!(e.state().pieces.iter().all(|p| p.at + p.len <= 55), "it is not the opened sample");
    }
    // The last sample is right already; the one before it is still mixed.
    let mut e = editor(vec![vec![1000; 56]], Some(28..56));
    for mute in [0..28, 55..56] {
        e.select(mute);
        e.apply_effect(Effect::Mute, false).unwrap();
    }
    e.crossfade_loop(2).unwrap();
    assert_eq!((&e.state().channels[0][53..], &e.state().treated), (&[1000, 500, 0][..], &vec![54..55]));
}

#[test]
fn a_crossfade_can_be_as_long_as_the_loop() {
    // Silence before a steady loop: every sample changes, the markers stay.
    let mut e = editor(vec![[vec![0; 100], vec![1000; 100]].concat()], Some(100..200));
    e.crossfade_loop(100).unwrap();
    let new = &e.state().channels[0][100..];
    assert_eq!((new[0], new[49], new[99]), (990, 500, 0));
    assert_eq!(e.state().loop_range, Some(100..200));
}
