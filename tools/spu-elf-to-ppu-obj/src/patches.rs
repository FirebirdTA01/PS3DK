use anyhow::{bail, Context, Result};

use crate::job_layout::JobLayout;

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct JqMetadataPatch {
    pub label: &'static str,
    pub offset: u32,
    pub output: Vec<u8>,
}

/// What the encoder writes into the image of a job with startup code
/// (e_flags 2).  `layout` gives the numbers.
pub fn expected_jq_patches(layout: &JobLayout) -> Result<Vec<JqMetadataPatch>> {
    let mut writable = Vec::with_capacity(12);
    for word in [layout.data_vaddr, layout.data_filesz, u32::MAX] {
        writable.extend_from_slice(&word.to_be_bytes());
    }
    Ok(vec![
        JqMetadataPatch {
            label: "JQ validator magic",
            offset: 0x20,
            output: b"bin2".to_vec(),
        },
        JqMetadataPatch {
            label: "zero memory in 16-byte units",
            offset: 0x2e,
            output: layout.zero_units()?.to_be_bytes().to_vec(),
        },
        JqMetadataPatch {
            label: "JQ list of writable segments",
            offset: 0x50,
            output: writable,
        },
    ])
}

pub fn apply_jq_patches(image: &mut [u8], layout: &JobLayout) -> Result<()> {
    for patch in expected_jq_patches(layout)? {
        let start = patch.offset as usize;
        let end = start + patch.output.len();
        if end > image.len() {
            bail!(
                "JQ metadata patch '{}' at 0x{:x} extends past LS image size 0x{:x}",
                patch.label,
                patch.offset,
                image.len()
            );
        }
        image[start..end].copy_from_slice(&patch.output);
    }
    Ok(())
}

/// The image a jobbin2 carries: the loaded part of `raw_ls_image` (which
/// starts at `layout.base`) with the words the job manager reads.
pub fn final_ls_image(raw_ls_image: &[u8], e_flags: u32, layout: &JobLayout) -> Result<Vec<u8>> {
    let mut image = raw_ls_image
        .get(..layout.file_size as usize)
        .context("the loaded part is larger than the image")?
        .to_vec();
    match e_flags {
        1 => {
            // the job manager checks for the BINARY2 marker at offset 0x20
            if image.get(0x20..0x24).is_some_and(|s| s.iter().all(|b| *b == 0)) {
                image[0x20..0x24].copy_from_slice(b"bin2");
            }
            image
                .get_mut(0x2e..0x30)
                .context("the image is too small for a SPURS job")?
                .copy_from_slice(&layout.zero_units()?.to_be_bytes());
        }
        2 => apply_jq_patches(&mut image, layout)?,
        other => bail!("unsupported SPURS job e_flags {other}; supported values are 1 and 2"),
    }
    Ok(image)
}

#[cfg(test)]
mod tests {
    use super::*;

    const LAYOUT: JobLayout =
        JobLayout { base: 0, data_vaddr: 0x500, data_filesz: 0x30, file_size: 0x530, zero_size: 0x5c0 };

    #[test]
    fn jq_patch_set_matches_the_measured_image() {
        let mut image = vec![0xa5u8; 0xaf0];
        image[0x5c..0x60].copy_from_slice(&0x40200000u32.to_be_bytes());
        let image = final_ls_image(&image, 2, &LAYOUT).unwrap();
        assert_eq!(image.len(), 0x530);
        assert_eq!(&image[0x20..0x24], b"bin2");
        assert_eq!(&image[0x2c..0x30], &[0xa5, 0xa5, 0x00, 0x5c]);
        let words: Vec<u32> = image[0x50..0x60].chunks(4).map(|w| u32::from_be_bytes(w.try_into().unwrap())).collect();
        assert_eq!(words, vec![0x500, 0x30, 0xffff_ffff, 0x4020_0000]);
    }

    #[test]
    fn eflags_one_gets_only_the_zero_memory_count() {
        let raw = vec![0xa5u8; 0xaf0];
        let image = final_ls_image(&raw, 1, &LAYOUT).unwrap();
        assert_eq!(&image[0x2e..0x30], &[0x00, 0x5c]);
        let mut same = image.clone();
        same[0x2e..0x30].fill(0xa5);
        assert_eq!(same, raw[..0x530]);
    }
}
