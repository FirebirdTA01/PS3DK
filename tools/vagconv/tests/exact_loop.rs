//! Exact-loop conversion against an ordinary encode and a sound with the loop unrolled.
use std::f64::consts::TAU;
use std::path::Path;

use project_file::VagLoop;
use vagconv::encoding::{encode_exact_loop, LoopFit};
use vagconv::{encode_vag_channel, vag_info, PcmSound, SoundFormat, VagPlayer};

fn mono(rate: u32, samples: Vec<i16>) -> PcmSound {
    PcmSound { format: SoundFormat::Wav, samples, sample_rate: rate, channels: 1, stored_loop: None }
}

fn fit(sound: &PcmSound, start: usize, end: usize) -> Result<(Vec<u8>, LoopFit), String> {
    let spec = VagLoop::Range { start: start as u64, end: end as u64 };
    encode_exact_loop(Path::new("tone.wav"), sound, spec, None, None, |_| {})
        .map(|(mut data, fit)| (data.remove(0), fit))
        .map_err(|e| e.to_string())
}

fn sine(start: usize, len: usize, cycles: usize, phase: f64, peak: f64) -> Vec<i16> {
    (0..start + len).map(|i| {
        let turns = cycles as f64 * (i as f64 - start as f64) / len as f64;
        (peak * (phase + TAU * turns).sin()).round() as i16
    }).collect()
}

#[test]
fn mono_pitch_length_and_tail() {
    for rate in [8000, 44100, 48000] {
        for len in [267, 281, 293] {
            let mut sound = mono(rate, sine(0, len, 7, 0.3, 20000.0));
            let (data, plan) = fit(&sound, 0, len).unwrap();
            let info = vag_info(&data).unwrap();
            assert_eq!(info.loop_range, Some((0, 280)));
            assert_eq!(info.sample_rate, (rate * 280 + len as u32 / 2) / len as u32);
            let pcm: Vec<_> = VagPlayer::new(&data).unwrap().take(10).flatten().collect();
            let crossings = pcm.windows(2).filter(|p| p[0] < 0 && p[1] >= 0).count();
            assert_eq!(crossings, 7);
            let hz = crossings as f64 * f64::from(info.sample_rate) / 280.0;
            let original = 7.0 * f64::from(rate) / len as f64;
            let cents = 1200.0 * (hz / original).log2();
            assert!(cents.abs() <= 1.0 && (cents - plan.cents).abs() < 1e-8);
            sound.samples.extend([30000; 100]);
            assert_eq!(fit(&sound, 0, len).unwrap().0, data);
        }
    }
}

#[test]
fn three_passes_match_the_ordinary_encoder() {
    for (start, len, cycles, phase, peak) in [
        (0, 281, 3, 0.0, 20000.0), (0, 267, 10, 0.7, 20000.0), (0, 293, 8, 1.2, 20000.0),
        (101, 4801, 44, 0.0, 20000.0), (101, 4801, 44, 1.2, 20000.0),
        (101, 48000, 10, 0.0, 8192.0),
    ] {
        let sound = mono(48000, sine(start, len, cycles, phase, peak));
        let (data, plan) = fit(&sound, start, start + len).unwrap();
        let b = plan.target.0 as usize;
        let e = plan.target.1 as usize;
        let m = e - b;
        if len == 48000 {
            assert_eq!((b, e, plan.padding, plan.rate), (112, 48104, 11, 47992));
        }
        let fitted = sound_edit::resample_loop(&sound.samples, 1, start..start+len, b..e).unwrap();
        let ordinary = encode_vag_channel(&fitted, plan.rate, "", Some(plan.target)).unwrap();
        assert_eq!(data, ordinary);
        let laps = |bytes| VagPlayer::new(bytes).unwrap().flatten().skip(b).take(m * 3).collect::<Vec<_>>();
        let y = laps(&data);
        assert_eq!(y.len(), 3 * m);
        assert_eq!(y, laps(&ordinary));
        if start > 0 {
            assert_eq!(&y[m..2*m], &y[2*m..]);
        }
        let unrolled = [&fitted[..], &fitted[b..], &fitted[b..]].concat();
        let control = laps(&encode_vag_channel(&unrolled, plan.rate, "", None).unwrap());
        for p in [m, 2*m] {
            let step = |s: &[i16]| (i32::from(s[p]) - i32::from(s[p-1])).abs();
            println!("{len} frames, phase {phase}, join {} against unrolled {}", step(&y), step(&control));
            if len == 48000 {
                assert_eq!(&y[p-28..p+28], &control[p-28..p+28]);
                assert!(step(&y) <= 128);
            }
        }
    }
}

#[test]
fn exact_limits_and_padding_only() {
    let sound = mono(48000, sine(1, 280, 7, 0.3, 20000.0));
    let (data, plan) = fit(&sound, 1, 281).unwrap();
    assert_eq!((plan.rate, plan.padding, plan.target), (48000, 27, (28, 308)));
    let expected = [vec![0; 27], sound.samples.clone()].concat();
    assert_eq!(data, encode_vag_channel(&expected, 48000, "", Some((28, 308))).unwrap());
    assert!(fit(&sound, 0, 240).is_ok()); // 240 -> 252, exactly 5%
    assert!(fit(&sound, 0, 239).unwrap_err().contains("5%"));
    assert!(fit(&sound, 0, 282).is_err());
    assert!(fit(&sound, 10, 10).is_err());
    assert!(fit(&sound, 0, 15).is_err());
    assert!(fit(&mono(100, vec![0; 281]), 0, 281).unwrap_err().contains("cent"));
    assert!(fit(&mono(96000, vec![0; 267]), 0, 267).unwrap().1.rate > 96000);
}
