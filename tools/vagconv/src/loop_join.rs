//! The decoder carries its last two samples across the jump to the loop start.
use super::{choose_block, decode_sound_block, FILTER_F0, FILTER_F1, VAG_BLOCK_SIZE, VAG_SAMPLES_PER_BLOCK};

type Block = [u8; VAG_BLOCK_SIZE];
type History = [i32; 2];

// Keep the original shift, predictor and flags. Round to the closest nibble
// with the lower one winning ties, as in the ordinary search.
fn requantize(block: &mut Block, samples: &[i16], h: &mut History) {
    let filter = (block[0] >> 4) as usize;
    let unit = 4096 >> (block[0] & 15);
    block[2..].fill(0);
    for (i, &sample) in samples.iter().enumerate() {
        let pred = (h[0] * FILTER_F0[filter] + h[1] * FILTER_F1[filter] + 32) >> 6;
        let n = (i32::from(sample) - pred + (unit - 1) / 2)
            .div_euclid(unit)
            .clamp(-8, 7);
        *h = [(pred + n * unit).clamp(-32768, 32767), h[0]];
        block[2 + i / 2] |= (n as u8 & 15) << (4 * (i % 2));
    }
}

#[derive(Default)]
struct Score {
    entry: i64,
    total: i128,
    excess: [i32; 2],
    settled: bool,
}

// Use the real end history on every lap, including when the entire loop
// changed. Equal histories at the ends of laps 1 and 2 guarantee that lap 3
// and every later lap sound exactly like lap 2.
fn score(bytes: &[u8], prefix: &[Block], pcm: &[i16], mut h: History) -> Score {
    let mut score = Score::default();
    let step = (i32::from(pcm[0]) - i32::from(*pcm.last().unwrap())).abs();
    let mut replay = [0; 2];
    for lap in 0..3 {
        for (i, (data, samples)) in bytes
            .chunks_exact(VAG_BLOCK_SIZE)
            .zip(pcm.chunks_exact(VAG_SAMPLES_PER_BLOCK))
            .enumerate()
        {
            let prev = h;
            let block = prefix.get(i).unwrap_or_else(|| data.try_into().unwrap());
            let decoded = decode_sound_block(block, &mut h);
            // If the histories differ, compare the actual PCM. A predictor
            // can ignore the older sample or round both results to the same value.
            if lap == 2 && score.settled {
                if replay == prev {
                    replay = h;
                } else {
                    score.settled = decoded == decode_sound_block(block, &mut replay);
                }
            }
            let error: i64 = decoded
                .iter()
                .zip(samples)
                .map(|(&x, &y)| (i64::from(x) - i64::from(y)).pow(2))
                .sum();
            score.total += i128::from(error);
            if i == 0 {
                score.entry += error;
                if lap > 0 {
                    let actual = (i32::from(decoded[0]) - prev[0]).abs();
                    score.excess[lap - 1] = (actual - step).max(0);
                }
            }
        }
        if lap == 0 {
            replay = h;
            score.settled = true;
        }
    }
    score
}

// Demand a clear improvement at the join, independent of the length
// of the loop. Halve entry noise energy (3 dB) or halve both excess
// steps with lower entry noise. Each repeat pays once for any step above
// the source step, at the same weight as one sample.
fn better(before: &Score, after: &Score) -> bool {
    let [a, b] = before.excess;
    let [x, y] = after.excess;
    let smaller_steps = a > 0 && b > 0 && 2 * x <= a && 2 * y <= b;
    let charged = |s: &Score| s.total + s.excess.iter().map(|&v| i128::from(v).pow(2)).sum::<i128>();
    charged(after) < charged(before) && after.entry < before.entry && (2 * after.entry <= before.entry || smaller_steps)
}

pub(super) fn improve(bytes: &mut [u8], lead: &[i16], pcm: &[i16], intro: History, last: History) {
    if intro == last || bytes[0] >> 4 == 0 {
        return;
    }
    let before = score(bytes, &[], pcm, intro);
    // The file starts with a silent block. Otherwise a nonempty intro
    // contains at least one full block.
    let incoming = if lead.is_empty() {
        &[0, 0][..]
    } else {
        &lead[lead.len() - 2..]
    };
    if before.settled && incoming == &pcm[pcm.len() - 2..] {
        return;
    }
    // The first trial considers all predictors. If the repeats have not
    // settled, try the independent predictor once under the same tests.
    for filters in [5, 1] {
        let prefix = candidate(bytes, pcm, intro, last, filters);
        if prefix.is_empty() {
            if before.settled {
                return;
            }
            continue;
        }
        let after = score(bytes, &prefix, pcm, intro);
        if !after.settled {
            continue;
        }
        if better(&before, &after) {
            for (dst, block) in bytes.chunks_exact_mut(VAG_BLOCK_SIZE).zip(prefix) {
                dst.copy_from_slice(&block);
            }
        }
        break;
    }
}

fn candidate(bytes: &[u8], pcm: &[i16], intro: History, last: History, filters: u8) -> Vec<Block> {
    let step = (i32::from(pcm[0]) - i32::from(*pcm.last().unwrap())).abs();
    let mut h = intro;
    let mut entry = choose_block::<true>(pcm, &mut h, last, step, filters);
    entry[1] = bytes[1];
    if bytes[..VAG_BLOCK_SIZE] == entry {
        return Vec::new();
    }

    // Search the entry block once. The original suffix is already correct
    // as soon as both histories agree or prediction stops.
    let mut prefix = vec![entry];
    let mut old = intro;
    let mut blocks = bytes.chunks_exact(VAG_BLOCK_SIZE);
    decode_sound_block(blocks.next().unwrap().try_into().unwrap(), &mut old);
    for (data, samples) in blocks.zip(pcm[VAG_SAMPLES_PER_BLOCK..].chunks_exact(VAG_SAMPLES_PER_BLOCK)) {
        if h == old || data[0] >> 4 == 0 {
            break;
        }
        let mut block: Block = data.try_into().unwrap();
        decode_sound_block(&block, &mut old);
        requantize(&mut block, samples, &mut h);
        prefix.push(block);
    }

    prefix
}
