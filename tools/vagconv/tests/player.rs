//! Tests of `vag_info` and `VagPlayer`: the loop as a player goes through it.

use vagconv::{decode_vag, encode_vag_channel, vag_info, VagPlayer, FILTER_F0, FILTER_F1};

const SOUND: usize = 0x40;

/// A tone that dies away, so that its loop does not join.
fn decaying(blocks: usize) -> Vec<i16> {
    (0..blocks * 28).map(|i| (20_000.0 * (-(i as f64) / 900.0).exp() * (i as f64 * 0.125).sin()) as i16).collect()
}

fn vag(blocks: usize, range: Option<(u64, u64)>) -> Vec<u8> {
    encode_vag_channel(&decaying(blocks), 44_100, "tone", range).unwrap()
}

/// A second decoder, written from the format description: the blocks named in
/// `order`, with the two last samples kept from one to the next.
fn decode_in_order(file: &[u8], order: impl Iterator<Item = usize>) -> Vec<i16> {
    let (mut a, mut b) = (0i32, 0i32);
    let mut out = Vec::new();
    for n in order {
        let block = &file[SOUND + 16 * n..][..16];
        let (shift, filter) = (block[0] & 15, usize::from(block[0] >> 4));
        for i in 0..28 {
            let nibble = i32::from(block[2 + i / 2] >> (4 * (i % 2)) & 15);
            let value = if nibble > 7 { nibble - 16 } else { nibble } * 4096 >> shift;
            let sample = (value + ((a * FILTER_F0[filter] + b * FILTER_F1[filter] + 32) >> 6)).clamp(-32768, 32767);
            (a, b) = (sample, a);
            out.push(sample as i16);
        }
    }
    out
}

#[test]
fn info_reads_the_header_and_the_loop() {
    let info = vag_info(&vag(40, Some((280, 1120)))).unwrap();
    assert_eq!((info.version, info.sample_rate, info.name.as_str()), (0x20, 44_100, "tone"));
    assert_eq!((info.samples, info.loop_range), (1120, Some((280, 1120))));
    assert_eq!(vag_info(&vag(40, None)).unwrap().loop_range, None);
    // A loop of one block, and one over everything.
    assert_eq!(vag_info(&vag(40, Some((1092, 1120)))).unwrap().loop_range, Some((1092, 1120)));
    assert_eq!(vag_info(&vag(40, Some((0, 1120)))).unwrap().loop_range, Some((0, 1120)));
    // 0:28 is one block that is start and end: flags 7.
    let one = vag(40, Some((0, 28)));
    assert_eq!((one.len(), one[SOUND + 1]), (SOUND + 16, 7));
    assert_eq!(vag_info(&one).unwrap().loop_range, Some((0, 28)));
    assert_eq!(VagPlayer::new(&one).unwrap().take(3).flatten().collect::<Vec<_>>(), decode_in_order(&one, [0, 0, 0].into_iter()));
    // Without a loop the end block has flags 1; the 7 of the block behind it
    // is no loop.
    let plain = vag(40, None);
    assert_eq!((plain[SOUND + 16 * 39 + 1], plain[SOUND + 16 * 40 + 1]), (1, 7));
    // The sound behind the loop end is not in the file.
    assert_eq!(vag_info(&vag(40, Some((280, 560)))).unwrap().samples, 560);
}

#[test]
fn a_loop_goes_on_with_the_last_samples() {
    // The loop encoder can now remove the very difference this player
    // test needs. Use the original single-pass blocks with loop flags.
    let mut file = vag(40, Some((280, 1120)));
    let plain = vag(40, None);
    for (dst, src) in file[SOUND..].chunks_exact_mut(16).zip(plain[SOUND..].chunks_exact(16)) {
        dst[0] = src[0];
        dst[2..].copy_from_slice(&src[2..]);
    }
    let played: Vec<i16> = VagPlayer::new(&file).unwrap().take(40 + 3 * 30).flatten().collect();
    assert_eq!(played, decode_in_order(&file, (0..40).chain((10..40).cycle()).take(130)));
    // The first pass is the plain decode; the second one starts differently.
    let (once, _) = decode_vag(&file).unwrap();
    assert_eq!(played[..1120], once);
    let largest = (0..28).map(|i| (i32::from(played[1120 + i]) - i32::from(once[280 + i])).abs()).max().unwrap();
    assert!(largest > 1000, "the test sound must show the difference, got {largest}");
}

#[test]
fn a_sound_without_a_loop_ends() {
    let file = vag(40, None);
    let mut player = VagPlayer::new(&file).unwrap();
    let played: Vec<i16> = player.by_ref().take(1000).flatten().collect();
    assert_eq!(played, decode_vag(&file).unwrap().0);
    assert_eq!((player.next_sample(), player.next()), (1120, None));
}

#[test]
fn the_flags_decide_where_a_loop_starts() {
    // End and repeat without a loop start: back to the first block.
    let mut file = vag(6, Some((56, 168)));
    file[SOUND + 16 * 2 + 1] = 2;
    assert_eq!(vag_info(&file).unwrap().loop_range, Some((0, 168)));
    let played: Vec<i16> = VagPlayer::new(&file).unwrap().take(9).flatten().collect();
    assert_eq!(played, decode_in_order(&file, (0..6).chain(0..3)));
    // Two loop starts: the last one counts.
    let mut file = vag(6, Some((56, 168)));
    file[SOUND + 16 * 4 + 1] = 6;
    assert_eq!(vag_info(&file).unwrap().loop_range, Some((112, 168)));
    // A loop start but no repeat flag at the end: no loop.
    let mut file = vag(6, Some((56, 168)));
    file[SOUND + 16 * 5 + 1] = 1;
    assert_eq!(vag_info(&file).unwrap().loop_range, None);
    assert_eq!(VagPlayer::new(&file).unwrap().take(1000).count(), 6);
}

#[test]
fn position_follows_the_loop() {
    let file = vag(6, Some((56, 168)));
    let mut player = VagPlayer::new(&file).unwrap();
    let positions: Vec<usize> = (0..9).map(|_| { player.next(); player.next_sample() }).collect();
    assert_eq!(positions, [28, 56, 84, 112, 140, 168, 84, 112, 140]);
}

#[test]
fn a_file_without_sound_blocks_is_empty() {
    let mut file = vag(1, None)[..SOUND].to_vec();
    file[0x0C..0x10].copy_from_slice(&16u32.to_be_bytes());
    assert_eq!((vag_info(&file).unwrap().samples, vag_info(&file).unwrap().loop_range), (0, None));
    assert_eq!(VagPlayer::new(&file).unwrap().next(), None);
}

#[test]
fn damaged_files_are_refused_like_decode() {
    let good = vag(6, Some((56, 168)));
    for cut in 0..good.len() {
        let bad = &good[..cut];
        let want = decode_vag(bad).unwrap_err().to_string();
        assert_eq!(vag_info(bad).unwrap_err().to_string(), want);
        assert_eq!(VagPlayer::new(bad).unwrap_err().to_string(), want);
    }
}
