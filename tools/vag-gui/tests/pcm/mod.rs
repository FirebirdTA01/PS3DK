// 112 frames. Left and right differ, and the stored range 28..84 is
// different from both the explicit range 0..56 and the whole sound.
pub fn source(kind: &str, channels: u16) -> Vec<u8> {
    let samples: Vec<i16> = (0..112 * channels).map(|i| ((i32::from(i) * 271) % 30000 - 15000) as i16).collect();
    if kind == "wav" {
        let mut b = vagconv::write_wav(&samples, channels, 22050).unwrap();
        b.extend(b"smpl");
        b.extend(60u32.to_le_bytes());
        b.extend([0; 28]);
        for value in [1u32, 0, 1, 0, 28, 83, 0, 0] {
            b.extend(value.to_le_bytes());
        }
        let size = b.len() as u32 - 8;
        b[4..8].copy_from_slice(&size.to_le_bytes());
        return b;
    }
    fn chunk(b: &mut Vec<u8>, tag: &[u8; 4], data: &[u8]) {
        b.extend(tag);
        b.extend((data.len() as u32).to_be_bytes());
        b.extend(data);
        if data.len() % 2 != 0 {
            b.push(0);
        }
    }
    let little = kind == "aifc";
    let mut data = if little { b"AIFC".to_vec() } else { b"AIFF".to_vec() };
    let mut comm = channels.to_be_bytes().to_vec();
    comm.extend(112u32.to_be_bytes());
    comm.extend(16u16.to_be_bytes());
    comm.extend([0x40, 0x0d, 0xac, 0x44, 0, 0, 0, 0, 0, 0]); // 22050 Hz
    if little {
        chunk(&mut data, b"FVER", &0xa2805140u32.to_be_bytes());
        comm.extend(b"sowt\0\0");
    }
    chunk(&mut data, b"COMM", &comm);
    chunk(&mut data, b"MARK", &[0, 2, 0, 1, 0, 0, 0, 28, 0, 0, 0, 2, 0, 0, 0, 84, 0, 0]);
    let mut inst = [0; 20];
    inst[8..14].copy_from_slice(&[0, 1, 0, 1, 0, 2]);
    chunk(&mut data, b"INST", &inst);
    let mut pcm = vec![0; 8];
    for v in samples {
        pcm.extend(if little { v.to_le_bytes() } else { v.to_be_bytes() });
    }
    chunk(&mut data, b"SSND", &pcm);
    let mut form = Vec::new();
    chunk(&mut form, b"FORM", &data);
    form
}
