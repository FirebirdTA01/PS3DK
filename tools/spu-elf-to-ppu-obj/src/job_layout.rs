//! Which part of a job's local-store image a jobbin2 image carries.
//!
//! The image ends with the file part of the writable segment.  The zero
//! memory (.bss) behind it is only counted: in the job header (low half of
//! word 0), in the image itself (halfword 0x2e) and, for a job with startup
//! code, through the list of writable segments at 0x50.

use anyhow::{bail, Context, Result};

use crate::spu_elf::ProgramHeaderReport;

const PT_LOAD: u32 = 1;
const PF_W: u32 = 2;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct JobLayout {
    /// The lowest load address.
    pub base: u32,
    /// Where the writable segment starts, and its size in the file.
    pub data_vaddr: u32,
    pub data_filesz: u32,
    /// Bytes that are loaded, from `base`; a multiple of 16.
    pub file_size: u32,
    /// Bytes of zero memory behind them; a multiple of 16.
    pub zero_size: u32,
}

impl JobLayout {
    /// `base` and `end` (a multiple of 16) bound all segments.
    pub fn new(program_headers: &[ProgramHeaderReport], base: u32, end: u32) -> Result<Self> {
        let loads = || program_headers.iter().filter(|ph| ph.p_type == PT_LOAD);
        let mut writable = loads().filter(|ph| ph.p_flags & PF_W != 0);
        let Some(data) = writable.next() else {
            // Nothing to count: the whole image is loaded.
            return Ok(Self { base, data_vaddr: end, data_filesz: 0, file_size: end - base, zero_size: 0 });
        };
        if writable.next().is_some() {
            bail!("a SPURS job has one writable segment at most");
        }
        if let Some(ph) = loads().find(|ph| {
            ph.p_flags & PF_W == 0 && ph.p_memsz > 0 && ph.p_vaddr.saturating_add(ph.p_memsz) > data.p_vaddr
        }) {
            bail!(
                "the writable segment of a SPURS job must be the last one; a read-only segment ends at {:#x}, behind {:#x}",
                ph.p_vaddr.saturating_add(ph.p_memsz),
                data.p_vaddr
            );
        }
        let file_end = data
            .p_vaddr
            .checked_add(data.p_filesz)
            .and_then(|v| v.checked_add(15))
            .context("the writable segment is outside local store")?
            & !15;
        if data.p_vaddr < base || file_end > end {
            bail!("the writable segment is outside the image");
        }
        Ok(Self {
            base,
            data_vaddr: data.p_vaddr,
            data_filesz: data.p_filesz,
            file_size: file_end - base,
            zero_size: end - file_end,
        })
    }

    /// The zero memory in the 16-byte units of the job header.
    pub fn zero_units(&self) -> Result<u16> {
        u16::try_from(self.zero_size >> 4)
            .with_context(|| format!("zero memory of {:#x} bytes is too large for a job", self.zero_size))
    }
}

#[cfg(test)]
mod tests {
    use super::JobLayout;
    use crate::spu_elf::ProgramHeaderReport;

    fn load(vaddr: u32, filesz: u32, memsz: u32, flags: u32) -> ProgramHeaderReport {
        ProgramHeaderReport {
            index: 0,
            p_type: 1,
            p_offset: 0,
            p_vaddr: vaddr,
            p_paddr: vaddr,
            p_filesz: filesz,
            p_memsz: memsz,
            p_flags: flags,
            p_align: 0x80,
        }
    }

    #[test]
    fn zero_memory_is_counted_and_not_loaded() {
        let l = JobLayout::new(&[load(0, 0x4c0, 0x4c0, 5), load(0x500, 0x30, 0x5f0, 6)], 0, 0xaf0).unwrap();
        assert_eq!(l, JobLayout { base: 0, data_vaddr: 0x500, data_filesz: 0x30, file_size: 0x530, zero_size: 0x5c0 });
        assert_eq!(l.zero_units().unwrap(), 0x5c);
    }

    #[test]
    fn sizes_count_from_the_load_address() {
        let l = JobLayout::new(&[load(0x4c00, 0x60, 0x60, 5), load(0x4c80, 0, 0x4b0, 6)], 0x4c00, 0x5130).unwrap();
        assert_eq!((l.file_size, l.zero_size), (0x80, 0x4b0));
    }

    #[test]
    fn data_of_an_odd_size_is_loaded_in_whole_quadwords() {
        let l = JobLayout::new(&[load(0, 0x80, 0x80, 5), load(0x80, 0x15, 0x50, 6)], 0, 0xd0).unwrap();
        assert_eq!((l.data_filesz, l.file_size, l.zero_size), (0x15, 0xa0, 0x30));
    }

    #[test]
    fn without_a_writable_segment_everything_is_loaded() {
        let l = JobLayout::new(&[load(0, 0x80, 0x80, 5)], 0, 0x80).unwrap();
        assert_eq!((l.data_vaddr, l.data_filesz, l.file_size, l.zero_size), (0x80, 0, 0x80, 0));
    }

    #[test]
    fn shapes_the_header_cannot_describe_are_refused() {
        let two = [load(0, 0x80, 0x80, 5), load(0x80, 16, 16, 6), load(0x100, 16, 16, 6)];
        assert!(JobLayout::new(&two, 0, 0x110).is_err());
        let text_behind = [load(0x80, 16, 0x40, 6), load(0x100, 0x80, 0x80, 5)];
        assert!(JobLayout::new(&text_behind, 0x80, 0x180).is_err());
    }
}
