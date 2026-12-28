//! Whether data is known as H.264 by its first parameter set.

mod h264;

use h264::*;
use pamftool::begins_as_avc;

const DELIMITER: [u8; 6] = [0, 0, 0, 1, 9, 0x10];
const NEXT: [u8; 6] = [0, 0, 0, 1, 0x68, 0xEE];

/// The fields up to the size; `format` writes those that only the high profiles have.
fn start(profile: u32, format: impl Fn(&mut BitWriter)) -> BitWriter {
    let mut b = BitWriter::default();
    b.u(8, profile).u(8, 0).u(8, 31).ue(0);
    format(&mut b);
    b
}

/// The order type 2, 640 x 480, progressive, no crop.
fn picture(b: &mut BitWriter) {
    b.ue(0).ue(2).ue(2).u(1, 0).ue(39).ue(29).u(1, 1).u(1, 1).u(1, 0);
}

/// A VUI with nothing before the HRD blocks.
fn vui(b: &mut BitWriter) {
    b.u(1, 1).u(5, 0);
}

fn hrd(b: &mut BitWriter, count: u32) {
    b.u(1, 1).ue(count - 1).u(8, 0x12);
    (0..count).for_each(|i| {
        b.ue(1000 + i).ue(2000).u(1, 0);
    });
    b.u(20, 0xBDEF7);
}

/// Known with and without a delimiter, and only as long as its end is right.
fn check(name: &str, b: &BitWriter) {
    let sps = b.nal(0x67, 0);
    for data in [[&sps[..], &NEXT].concat(), [&DELIMITER[..], &sps, &NEXT].concat(), sps.clone()] {
        assert!(begins_as_avc(&data), "{name}");
    }
    let longer = [&sps[..], &[0x55], &NEXT].concat();
    assert!(!begins_as_avc(&longer), "{name} with a byte more");
    let shorter = [&sps[..sps.len() - 2], &NEXT].concat();
    assert!(!begins_as_avc(&shorter), "{name} without its end");
    let other = [&[0, 0, 0, 1, 0x65][..], &sps[5..], &NEXT].concat();
    assert!(!begins_as_avc(&other), "{name} in another unit");
}

#[test]
fn a_parameter_set_of_each_profile_is_known() {
    for profile in [66, 77, 88] {
        let mut b = start(profile, |_| ());
        picture(&mut b);
        b.u(1, 0);
        check(&format!("profile {profile}"), &b);
    }
    let mut b = start(33, |_| ());
    picture(&mut b);
    b.u(1, 0);
    assert!(!begins_as_avc(&b.nal(0x67, 0)), "there is no profile 33");
}

#[test]
fn the_fields_of_the_high_profiles_are_read() {
    // 4:2:0, 4:2:2 and 4:4:4 with 10 bits; the last two have a flag more, and 12 lists.
    for (profile, chroma, lists) in [(100, 1, 8), (110, 1, 8), (122, 2, 8), (244, 3, 12), (44, 3, 12)] {
        for with_lists in [false, true] {
            let mut b = start(profile, |b| {
                b.ue(chroma);
                if chroma == 3 {
                    b.u(1, 0);
                }
                b.ue(2).ue(2).u(1, 0).u(1, with_lists.into());
                if with_lists {
                    // The first and the last list end at once (delta -8), the others are not there.
                    b.u(1, 1).ue(16).u(lists - 2, 0).u(1, 1).ue(16);
                }
            });
            picture(&mut b);
            b.u(1, 0);
            check(&format!("profile {profile}, lists {with_lists}"), &b);
        }
    }
}

#[test]
fn the_other_order_types_and_interlaced_video_are_read() {
    let mut b = start(77, |_| ());
    // Type 1 with three offsets, interlaced, with a crop.
    b.ue(0).ue(1).u(1, 0).ue(3).ue(4).ue(3).ue(1).ue(2).ue(3);
    b.ue(2).u(1, 0).ue(119).ue(33).u(1, 0).u(1, 1).u(1, 1).u(1, 1).ue(0).ue(0).ue(0).ue(2).u(1, 0);
    check("order type 1", &b);
    for video in [Video::default(), Video { progressive: false, ..Video::default() }, Video { profile: 100, ..Video::default() }] {
        assert!(begins_as_avc(&video.sps()));
    }
}

#[test]
fn everything_behind_the_timing_is_read() {
    for (nal, vcl, limits) in [(0, 0, true), (1, 0, false), (0, 1, true), (2, 32, true)] {
        let mut b = start(77, |_| ());
        picture(&mut b);
        vui(&mut b);
        for count in [nal, vcl] {
            match count {
                0 => {
                    b.u(1, 0);
                }
                n => hrd(&mut b, n),
            }
        }
        if nal + vcl > 0 {
            b.u(1, 0);
        }
        b.u(1, 1).u(1, limits.into());
        if limits {
            b.u(1, 1).ue(0).ue(0).ue(10).ue(10).ue(2).ue(4);
        }
        check(&format!("HRD {nal} and {vcl}, limits {limits}"), &b);
    }
}
