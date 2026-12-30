//! Writes the blocks of a VAG file in the order a player reads them, as 16 bit
//! little endian samples.  `vagconv decode` gives one pass only; a sound with a
//! loop goes on here.  tests/sdk/hello-ppu-vag-test.sh compares the decoder of
//! samples/audio/hello-ppu-vag with it.
//!
//!   vag-play-blocks IN.vag BLOCKS OUT.raw

use vagconv::VagPlayer;

fn main() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let [input, blocks, output] = args.as_slice() else {
        return Err("usage: vag-play-blocks IN.vag BLOCKS OUT.raw".into());
    };
    let player = VagPlayer::new(&std::fs::read(input)?)?;
    let bytes: Vec<u8> = player.take(blocks.parse()?).flatten().flat_map(i16::to_le_bytes).collect();
    std::fs::write(output, bytes)?;
    Ok(())
}
