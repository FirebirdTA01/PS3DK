/*
 * sprx-linker — post-link ELF fixups for CellOS Lv-2 user binaries.
 *
 * Fork of PSL1GHT's sprxlinker (MIT). Preserves the tool's two
 * essential roles: filling in per-stub import counts in .lib.stub,
 * and packing the compact (func_lo32, rtoc_lo32) pair into .opd
 * descriptors for the Lv-2 loader.
 *
 * Differences from upstream:
 *   - Accepts both the PSL1GHT-legacy 40-byte (.sys_proc_prx_param
 *     size = 0x28) and the spec-correct 64-byte (size = 0x40) prx
 *     param layouts. The check is narrowed to the magic word only
 *     (0x1b434cec at offset 4); the size field is no longer part of
 *     the identity check.
 *   - Skips the EI_OSABI rewrite: the PPU toolchain's binutils
 *     emits the correct byte directly when .sys_proc_prx_param is
 *     present (see patches/ppu/binutils-2.42/0001-*.patch).
 *   - Skips the .opd packing step when the section already uses the
 *     spec-correct 8-byte descriptor stride. Only 24-byte ELFv1
 *     descriptors need the compat pack.
 *
 * The ABI contract is documented in docs/abi/cellos-lv2-abi-spec.md.
 */

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include <libelf.h>

#if defined(_WIN32)
#define OFLAGS		(O_RDWR|O_BINARY)
#else
#define OFLAGS		(O_RDWR)
#endif

#ifdef __BIG_ENDIAN__
#define BE16(num) (num)
#define BE32(num) (num)
#define BE64(num) (num)
#else
#define BE16(num) ((uint16_t)(((uint16_t)((num) << 8)) | (uint8_t)((num) >> 8)))
#define BE32(num) ((uint32_t)((uint32_t)BE16(num) << 16) | BE16(num >> 16))
#define BE64(num) ((uint64_t)((uint64_t)BE32(num) << 32ULL) | BE32(num >> 32ULL))
#endif

typedef struct _stub
{
	uint32_t header1;
	uint16_t header2;
	uint16_t imports;
	uint32_t zero1;
	uint32_t zero2;
	uint32_t name;
	uint32_t fnid;
	uint32_t stub;
	uint32_t zero3;
	uint32_t zero4;
	uint32_t zero5;
	uint32_t zero6;
} __attribute__((packed)) Stub;

typedef struct _opd64
{
	uint64_t func;
	uint64_t rtoc;
	uint64_t data;
} __attribute__((packed)) Opd24;

/* prx_magic: the 4-byte little-endian-on-disk = big-endian-as-integer
   marker at offset 4 of .sys_proc_prx_param. Size word (offset 0)
   intentionally not compared — both 0x28 and 0x40 are accepted. */
static const unsigned char PRX_MAGIC[4] = { 0x1b, 0x43, 0x4c, 0xec };
static const uint32_t PPC_NOP = 0x60000000;
static const uint32_t PPC_LD_R2_40_R1 = 0xe8410028;
static const uint32_t PPC_STD_R2_40_R1 = 0xf8410028;
static const uint32_t PPC_LWZ_R2_40_R1 = 0x80410028;
static const uint32_t PPC_STW_R2_40_R1 = 0x90410028;
static const uint32_t PPC_BCTR = 0x4e800420;
static const uint32_t PPC_BCTRL = 0x4e800421;

static Elf_Scn *getSection(Elf *elf, const char *name)
{
	Elf64_Ehdr *ehdr = elf64_getehdr(elf);
	if(!ehdr) return NULL;

	Elf_Data *data = elf_getdata(elf_getscn(elf, ehdr->e_shstrndx), NULL);
	if(!data) return NULL;

	for(Elf_Scn *scn = NULL; (scn = elf_nextscn(elf, scn));) {
		Elf64_Shdr *shdr = elf64_getshdr(scn);
		if(shdr && !strcmp(name, (const char *)data->d_buf + shdr->sh_name))
			return scn;
	}
	return NULL;
}

static int64_t sign_extend(int64_t value, unsigned bits)
{
	int64_t shift = 64 - bits;
	return (value << shift) >> shift;
}

static bool branch_target(uint32_t insn, uint64_t pc, uint64_t *target)
{
	uint32_t opcode = insn >> 26;
	uint32_t lk = insn & 1;
	if(opcode != 18 || !lk)
		return false;

	int64_t disp = sign_extend((int64_t)(insn & 0x03fffffc), 26);
	if(insn & 2) {
		*target = (uint64_t)disp;
	} else {
		*target = (uint64_t)((int64_t)pc + disp);
	}
	return true;
}

static bool section_contains(const Elf64_Shdr *shdr, uint64_t addr)
{
	return addr >= shdr->sh_addr && addr < shdr->sh_addr + shdr->sh_size;
}

/* Which kind of import stub a call targets. */
typedef enum {
	STUB_SELF_RESTORING,	/* not a tail call: restores r2 itself (or unknown) */
	STUB_TAIL_CALL_STW,	/* ILP32: stw r2,40(r1) ... bctr */
	STUB_TAIL_CALL_STD,	/* LP64:  std r2,40(r1) ... bctr */
} StubKind;

/* Does the import stub at `addr` leave the TOC restore to its caller?
   Import stubs in both ABIs save r2 and tail-call the export, so r2 holds
   the export's TOC when control returns to the caller.  The save width
   follows the ABI's TOC-save slot at 40(r1): ILP32 stubs save a 4-byte
   word (stw r2,40(r1) ... bctr), matching the compiler's own ILP32
   indirect-call save and restore, and LP64 stubs save the doubleword
   (std r2,40(r1) ... bctr).  A stub that calls the export itself (bctrl)
   and restores r2 before it returns, as ILP32 stubs from older stub
   archives do (they start with mflr), is left alone. */
static StubKind stub_kind(const Elf_Data *data, const Elf64_Shdr *shdr, uint64_t addr)
{
	const unsigned char *buf = (const unsigned char *)data->d_buf;
	size_t first = (size_t)(addr - shdr->sh_addr) / sizeof(uint32_t);
	size_t count = data->d_size / sizeof(uint32_t);
	StubKind kind = STUB_SELF_RESTORING;
	for(size_t i = first; i < count && i < first + 16; i++) {
		uint32_t insn;
		memcpy(&insn, buf + i * sizeof(uint32_t), sizeof(insn));
		insn = BE32(insn);
		if(i == first) {
			if(insn == PPC_STD_R2_40_R1)
				kind = STUB_TAIL_CALL_STD;
			else if(insn == PPC_STW_R2_40_R1)
				kind = STUB_TAIL_CALL_STW;
			else
				return STUB_SELF_RESTORING;
		}
		if(insn == PPC_BCTRL)
			return STUB_SELF_RESTORING;
		if(insn == PPC_BCTR)
			return kind;
	}
	return STUB_SELF_RESTORING;
}

/* Give every call to a tail-call import stub its TOC restore: the nop
   GCC leaves after the bl becomes the restore that matches the stub's
   save, lwz r2,40(r1) after an stw stub (ILP32) and ld r2,40(r1) after
   an std stub (LP64).  Which calls need it, and which width, is read
   from the stubs, so the fix does not depend on --lp64.  Only direct
   calls (bl) are rewritten; an indirect call through a function pointer
   restores r2 with the compiler's own sequence, which is why the stub's
   save width must match the ABI's. */
static int rewrite_lp64_sce_stub_toc_restores(int fd, Elf *elf)
{
	Elf_Scn *text = getSection(elf, ".text");
	Elf_Scn *sce_stub_text = getSection(elf, ".sceStub.text");
	if(!text || !sce_stub_text)
		return 0;

	Elf_Data *textdata = elf_getdata(text, NULL);
	Elf64_Shdr *textshdr = elf64_getshdr(text);
	Elf_Data *sce_stub_data = elf_getdata(sce_stub_text, NULL);
	Elf64_Shdr *sce_stub_shdr = elf64_getshdr(sce_stub_text);
	if(!textdata || !textshdr || !sce_stub_data || !sce_stub_shdr)
		return 0;

	unsigned char *buf = (unsigned char *)textdata->d_buf;
	size_t count = textdata->d_size / sizeof(uint32_t);
	int rewrites = 0;

	for(size_t i = 0; i < count; i++) {
		uint32_t insn;
		memcpy(&insn, buf + i * sizeof(uint32_t), sizeof(insn));
		insn = BE32(insn);

		uint64_t target = 0;
		if(!branch_target(insn, textshdr->sh_addr + i * sizeof(uint32_t), &target))
			continue;
		if(!section_contains(sce_stub_shdr, target))
			continue;
		StubKind kind = stub_kind(sce_stub_data, sce_stub_shdr, target);
		if(kind == STUB_SELF_RESTORING)
			continue;
		uint32_t restore = kind == STUB_TAIL_CALL_STW ? PPC_LWZ_R2_40_R1 : PPC_LD_R2_40_R1;
		uint32_t wrong_restore = kind == STUB_TAIL_CALL_STW ? PPC_LD_R2_40_R1 : PPC_LWZ_R2_40_R1;

		if(i + 1 == count) {
			fprintf(stderr,
			    "sprx-linker: the import call at 0x%llx is the last word "
			    "of .text, so its TOC cannot be restored.\n",
			    (unsigned long long)(textshdr->sh_addr + i * sizeof(uint32_t)));
			return -1;
		}

		uint32_t next;
		memcpy(&next, buf + (i + 1) * sizeof(uint32_t), sizeof(next));
		next = BE32(next);
		if(next == restore)
			continue;
		if(next == wrong_restore) {
			/* A restore of the other width reads the wrong bytes of the
			   save slot (or half of it). */
			fprintf(stderr,
			    "sprx-linker: the import call at 0x%llx is followed by "
			    "0x%08x, a TOC restore whose width does not match the "
			    "stub's %s save.\n",
			    (unsigned long long)(textshdr->sh_addr + i * sizeof(uint32_t)),
			    next, kind == STUB_TAIL_CALL_STW ? "4-byte stw" : "8-byte std");
			return -1;
		}
		if(next != PPC_NOP) {
			/* No slot for the restore: r2 would stay the export's TOC. */
			fprintf(stderr,
			    "sprx-linker: the import call at 0x%llx is followed by "
			    "0x%08x, not a nop, so its TOC cannot be restored.\n",
			    (unsigned long long)(textshdr->sh_addr + i * sizeof(uint32_t)),
			    next);
			return -1;
		}

		uint32_t replacement = BE32(restore);
		off_t off = (off_t)(textshdr->sh_offset + (i + 1) * sizeof(uint32_t));
		if(lseek(fd, off, SEEK_SET) < 0
		   || write(fd, &replacement, sizeof(replacement)) != (ssize_t)sizeof(replacement)) {
			fprintf(stderr,
			    "sprx-linker: write TOC restore failed at %s:%d\n",
			    __FILE__, __LINE__);
			return -1;
		}
		rewrites++;
	}

	return rewrites;
}

int main(int argc, char *argv[])
{
	const char *elf_path = NULL;
	for(int i = 1; i < argc; i++) {
		/* --lp64 is accepted for old build rules and changes nothing:
		   the stubs say which calls need a TOC restore. */
		if(!strcmp(argv[i], "--lp64")) {
			continue;
		} else if(!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
			printf("Usage: %s [--lp64] [elf path]\n", argv[0]);
			return 0;
		} else if(argv[i][0] == '-') {
			fprintf(stderr, "sprx-linker: unknown option: %s\n", argv[i]);
			return 1;
		} else if(!elf_path) {
			elf_path = argv[i];
		} else {
			fprintf(stderr, "sprx-linker: unexpected argument: %s\n", argv[i]);
			return 1;
		}
	}

	if(!elf_path) {
		fprintf(stderr, "Usage: %s [--lp64] [elf path]\n", argv[0]);
		return 1;
	}

	int fd = open(elf_path, OFLAGS);
	if(fd < 0) {
		fprintf(stderr, "sprx-linker: unable to open elf file: %s\n", elf_path);
		return 1;
	}

	/* Refuse a file that is not an ELF before libelf sees it.  A file of a
	   few random bytes can otherwise be accepted as a degenerate ELF and pass
	   through silently; the caller meant an ELF, so a bad magic is an error.
	   An ELF without the two sections stays a pass-through (below). */
	{
		unsigned char ident[EI_NIDENT];
		if(pread(fd, ident, sizeof(ident), 0) != (ssize_t)sizeof(ident)
		   || memcmp(ident, ELFMAG, SELFMAG) != 0) {
			fprintf(stderr, "sprx-linker: %s is not an ELF file\n", elf_path);
			close(fd);
			return 1;
		}
	}

	elf_version(EV_CURRENT);

	Elf *elf = elf_begin(fd, ELF_C_READ, NULL);
	if(!elf) {
		fprintf(stderr, "sprx-linker: libelf could not read elf file: %s\n",
			elf_errmsg(elf_errno()));
		close(fd);
		return 1;
	}

	if(rewrite_lp64_sce_stub_toc_restores(fd, elf) < 0) {
		elf_end(elf);
		close(fd);
		return 1;
	}

	/* Verify .sys_proc_prx_param identity. We check only the magic
	   word; the size word may be 0x28 (legacy PSL1GHT) or 0x40
	   (spec). */
	Elf_Scn *prx = getSection(elf, ".sys_proc_prx_param");
	if(!prx) {
		/* A freestanding ELF with no SPRX imports has no
		   .sceStub.text trampoline table either, and therefore
		   nothing for the SPRX loader to fix up — pass through.
		   Trampolines without the parameter section, on the other
		   hand, is a link-time defect that the SELF would carry
		   silently into runtime as unresolved imports, so fail
		   loudly. */
		Elf_Scn *sce_stub_text = getSection(elf, ".sceStub.text");
		if(sce_stub_text) {
			fprintf(stderr,
			    "sprx-linker: elf has .sceStub.text trampolines but "
			    "no .sys_proc_prx_param section — SPRX loader will be "
			    "unable to resolve imports at runtime.\n");
			elf_end(elf);
			close(fd);
			return 1;
		}
		fprintf(stderr, "sprx-linker: no .sys_proc_prx_param and no .sceStub.text — pass-through.\n");
		elf_end(elf);
		close(fd);
		return 0;
	}
	Elf_Data *prx_data = elf_getdata(prx, NULL);
	if(!prx_data || prx_data->d_size < 8
	   || memcmp((unsigned char *)prx_data->d_buf + 4, PRX_MAGIC, sizeof(PRX_MAGIC))) {
		fprintf(stderr,
		    "sprx-linker: .sys_proc_prx_param magic mismatch "
		    "(expected 0x1b434cec at offset 4).\n");
		elf_end(elf);
		close(fd);
		return 1;
	}

	/* Fix up per-stub import counts in .lib.stub. Each Stub covers a
	   contiguous run of FNID entries; we count the run by finding the
	   next FNID address and dividing by 4 (each FNID is 4 bytes). */
	Elf_Scn *stubsection = getSection(elf, ".lib.stub");
	if(stubsection) {
		Elf_Data *stubdata = elf_getdata(stubsection, NULL);
		Elf64_Shdr *stubshdr = elf64_getshdr(stubsection);
		Stub *stubbase = (Stub *)stubdata->d_buf;
		size_t stubcount = stubdata->d_size / sizeof(Stub);
		Elf_Scn *fnidsection = getSection(elf, ".rodata.sceFNID");
		if(fnidsection) {
			Elf64_Shdr *fnidshdr = elf64_getshdr(fnidsection);
			for(Stub *stub = stubbase; stub < stubbase + stubcount; stub++) {
				uint32_t fnid = BE32(stub->fnid);
				uint32_t end = fnidshdr->sh_addr + fnidshdr->sh_size;
				for(Stub *substub = stubbase; substub < (stubbase + stubcount); substub++) {
					if(stub == substub) continue;
					uint32_t newfnid = BE32(substub->fnid);
					if(newfnid >= fnid && newfnid < end) end = newfnid;
				}
				uint16_t fnidcount = (end - fnid) / 4;
				if(BE16(stub->imports) != fnidcount) {
					lseek(fd, stubshdr->sh_offset
					    + (stub - stubbase) * sizeof(Stub)
					    + offsetof(Stub, imports), SEEK_SET);
					uint16_t be_fnidcount = BE16(fnidcount);
					if(write(fd, &be_fnidcount, sizeof(be_fnidcount))
					    != (ssize_t)sizeof(be_fnidcount)) {
						fprintf(stderr,
						    "sprx-linker: write stub imports "
						    "failed at %s:%d\n",
						    __FILE__, __LINE__);
					}
				}
			}
		}
	}

	/* .opd compat packing. Only apply to 24-byte ELFv1 descriptors -
	   the spec-correct 8-byte descriptors need no post-processing.
	   Section alignment is not a reliable detector because the linker
	   script can force ALIGN(8) on a compact section.  Probe the first
	   24 bytes: in ELFv1 the third 8-byte field (env) is always 0; in
	   compact the same bytes are the next compact entry's
	   [func_4, toc_4] — both nonzero for any non-trivial binary. */
	Elf_Scn *opdsection = getSection(elf, ".opd");
	if(opdsection) {
		Elf_Data *opddata = elf_getdata(opdsection, NULL);
		Elf64_Shdr *opdshdr = elf64_getshdr(opdsection);
		if(opddata && opdshdr
		   && opddata->d_size % sizeof(Opd24) == 0
		   && opddata->d_size >= sizeof(Opd24)) {
			Opd24 *opdbase = (Opd24 *)opddata->d_buf;
			size_t opdcount = opddata->d_size / sizeof(Opd24);
			/* Compact .opd: env-shaped bytes are nonzero. */
			if(opdbase[0].data != 0) {
				/* compact - leave alone */
			} else {
				for(Opd24 *opd = opdbase; opd < (opdbase + opdcount); opd++) {
					opd->data = BE64(((BE64(opd->func) << 32ULL)
					                   | (BE64(opd->rtoc) & 0xffffffffULL)));
					lseek(fd, opdshdr->sh_offset
					    + (opd - opdbase) * sizeof(Opd24), SEEK_SET);
					if(write(fd, opd, sizeof(Opd24)) != (ssize_t)sizeof(Opd24)) {
						fprintf(stderr,
						    "sprx-linker: write opd failed at %s:%d\n",
						    __FILE__, __LINE__);
					}
				}
			}
		}
	}

	elf_end(elf);
	close(fd);
	return 0;
}
