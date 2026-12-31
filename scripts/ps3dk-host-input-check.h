/* ps3dk-host-input-check.h — input validation for the PSL1GHT host tools
 *
 * PS3DK addition.  Not part of PSL1GHT: this header is included by the
 * build-tree copies that scripts/gen-*-source.sh emit, never by the vendored
 * source.  It gives package_finalize, make_self and fself one place to check
 * the file they are given before any header field is used as an offset or a
 * length.  The check is deliberately small: it refuses a file that is too
 * short for its own headers; it is not a full ELF or PKG validator.
 *
 * All length arithmetic is done in 64 bits and compared by subtraction
 * (size > length - offset) so that a huge or negative offset cannot wrap.
 */
#ifndef PS3DK_HOST_INPUT_CHECK_H
#define PS3DK_HOST_INPUT_CHECK_H

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>

/* Refuse the run with one message and exit 1.  The vendored tools have no
 * common error path, so each generator calls ps3dk_refuse() at the point where
 * the file is known to be bad, before anything is written back.  Every message
 * names the file: "ps3dk: <path>: <what is wrong>". */
static void ps3dk_refuse(const char *path, const char *what) {
    fprintf(stderr, "ps3dk: %s: %s\n", path, what);
    exit(1);
}

/* Read the whole file into *data (malloc'd) and return its length, or exit 1.
 * Returns the byte count on success.  *data is only set on success.  A missing,
 * empty, unreadable, short-read or too-long-to-fit-an-int file is refused here,
 * so a caller never sees a NULL buffer or a partial read. */
static int64_t ps3dk_read_file(const char *path, unsigned char **data) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "ps3dk: %s: cannot read: %s\n", path, strerror(errno));
        exit(1);
    }
    if (fseek(f, 0, SEEK_END) != 0) { ps3dk_refuse(path, "cannot seek"); }
    long end = ftell(f);
    if (end < 0) { ps3dk_refuse(path, "cannot measure length"); }
    if (end == 0) { ps3dk_refuse(path, "file is empty"); }
    /* The tools keep the length in an int; refuse a file that cannot fit. */
    if ((int64_t)end > (int64_t)INT32_MAX) {
        ps3dk_refuse(path, "file is larger than 2 GiB - 1 byte");
    }
    if (fseek(f, 0, SEEK_SET) != 0) { ps3dk_refuse(path, "cannot rewind"); }
    unsigned char *buf = (unsigned char *)malloc((size_t)end);
    if (!buf) { ps3dk_refuse(path, "out of memory"); }
    size_t got = fread(buf, 1, (size_t)end, f);
    fclose(f);
    if ((int64_t)got != (int64_t)end) { ps3dk_refuse(path, "short read"); }
    *data = buf;
    return (int64_t)end;
}

/* A file of at least `need` bytes, checked by subtraction so nothing overflows. */
static int ps3dk_has_len(int64_t length, int64_t offset, int64_t need) {
    if (offset < 0 || need < 0) { return 0; }
    if (offset > length) { return 0; }
    /* length - offset >= need, without computing length - offset + need. */
    return (length - offset) >= need;
}

/* Validate an ELF64 image that a host tool is about to read header fields from.
 *
 * `data` points at the first byte of the file, `length` is its size and `path`
 * is the file name every message names.  We refuse a file that is too short for
 * its own headers; we do not write a full ELF validator.  Checks, all in 64
 * bits and by subtraction:
 *   - the ELF magic (0x7f 'E' 'L' 'F');
 *   - the file is a 64-bit ELF (e_ident[4] == 2) of a known endianness
 *     (e_ident[5] is 1 or 2);
 *   - the file header (e_ehsize bytes at 0) is inside the file;
 *   - with entries, e_phentsize is 56 and e_shentsize is 64 — the tools use
 *     sizeof(Elf64_Phdr) and sizeof(Elf64_Shdr), and an e_phentsize of 0 would
 *     make the loop below read behind the table;
 *   - the program header table (e_phoff, e_phnum * e_phentsize) is inside;
 *   - the section header table (e_shoff, e_shnum * e_shentsize) is inside, but
 *     only when e_shnum is not 0 — a stripped ELF with no sections must pass;
 *   - every program header entry with p_filesz != 0 has p_offset + p_filesz
 *     inside the file — make_self copies every segment, not only PT_LOAD.
 *
 * Field offsets of the ELF64 file header: e_phoff 0x20, e_shoff 0x28,
 * e_ehsize 0x34, e_phentsize 0x36, e_phnum 0x38, e_shentsize 0x3A,
 * e_shnum 0x3C, e_shstrndx 0x3E; the header ends at 0x40. */
static void ps3dk_check_elf(const unsigned char *data, int64_t length,
                            const char *path) {
    if (length < 64) {
        ps3dk_refuse(path, "file is shorter than an ELF64 file header");
    }
    if (!(data[0] == 0x7f && data[1] == 'E' && data[2] == 'L' && data[3] == 'F')) {
        ps3dk_refuse(path, "file is not an ELF (bad magic)");
    }
    if (data[4] != 2) {
        ps3dk_refuse(path, "file is not a 64-bit ELF");
    }
    if (data[5] != 1 && data[5] != 2) {
        ps3dk_refuse(path, "file has an unknown ELF endianness");
    }

    /* The ELF header's own fields are in the file's endianness (e_ident[EI_DATA]
     * at byte 5: 1 = little, 2 = big).  A PPU/PS3 ELF is big-endian, so reading
     * the offsets little-endian would misread every field.  Read them the way the
     * file says.  (p) is parenthesised so a call like PS3DK_U64(data + off)
     * casts the sum, not the pointer. */
    const int ps3dk_big = (data[5] == 2);
    #define PS3DK_U16(p) ((int64_t)(ps3dk_big \
        ? (((const unsigned char *)(p))[0] << 8) | ((const unsigned char *)(p))[1] \
        : (((const unsigned char *)(p))[0]) | (((const unsigned char *)(p))[1] << 8)))
    #define PS3DK_U32(p) ((int64_t)(ps3dk_big \
        ? ((uint32_t)((const unsigned char *)(p))[0] << 24) | ((uint32_t)((const unsigned char *)(p))[1] << 16) | ((uint32_t)((const unsigned char *)(p))[2] << 8) | ((uint32_t)((const unsigned char *)(p))[3]) \
        : ((uint32_t)((const unsigned char *)(p))[0]) | ((uint32_t)((const unsigned char *)(p))[1] << 8) | ((uint32_t)((const unsigned char *)(p))[2] << 16) | ((uint32_t)((const unsigned char *)(p))[3] << 24)))
    #define PS3DK_U64(p) ((int64_t)(ps3dk_big \
        ? ((uint64_t)((const unsigned char *)(p))[0] << 56) | ((uint64_t)((const unsigned char *)(p))[1] << 48) | ((uint64_t)((const unsigned char *)(p))[2] << 40) | ((uint64_t)((const unsigned char *)(p))[3] << 32) | ((uint64_t)((const unsigned char *)(p))[4] << 24) | ((uint64_t)((const unsigned char *)(p))[5] << 16) | ((uint64_t)((const unsigned char *)(p))[6] << 8) | ((uint64_t)((const unsigned char *)(p))[7]) \
        : ((uint64_t)((const unsigned char *)(p))[0]) | ((uint64_t)((const unsigned char *)(p))[1] << 8) | ((uint64_t)((const unsigned char *)(p))[2] << 16) | ((uint64_t)((const unsigned char *)(p))[3] << 24) | ((uint64_t)((const unsigned char *)(p))[4] << 32) | ((uint64_t)((const unsigned char *)(p))[5] << 40) | ((uint64_t)((const unsigned char *)(p))[6] << 48) | ((uint64_t)((const unsigned char *)(p))[7] << 56)))

    int64_t e_ehsize   = PS3DK_U16(data + 0x34);
    int64_t e_phoff    = PS3DK_U64(data + 0x20);
    int64_t e_phnum    = PS3DK_U16(data + 0x38);
    int64_t e_phentsize= PS3DK_U16(data + 0x36);
    int64_t e_shoff    = PS3DK_U64(data + 0x28);
    int64_t e_shnum    = PS3DK_U16(data + 0x3C);
    int64_t e_shentsize= PS3DK_U16(data + 0x3A);

    /* The file header itself must be inside the file. */
    if (e_ehsize <= 0 || !ps3dk_has_len(length, 0, e_ehsize)) {
        ps3dk_refuse(path, "ELF file header (e_ehsize) lies outside the file");
    }
    /* The tools read entries as sizeof(Elf64_Phdr) and sizeof(Elf64_Shdr);
     * an entry size of anything else reads the wrong bytes. */
    if (e_phnum > 0 && e_phentsize != 56) {
        ps3dk_refuse(path, "ELF e_phentsize is not 56 with entries present");
    }
    if (e_shnum > 0 && e_shentsize != 64) {
        ps3dk_refuse(path, "ELF e_shentsize is not 64 with entries present");
    }
    /* The program header table must be inside the file. */
    if (e_phnum > 0 && !ps3dk_has_len(length, e_phoff, e_phnum * e_phentsize)) {
        ps3dk_refuse(path, "ELF program header table (e_phoff + e_phnum) lies outside the file");
    }
    /* The section header table, only when there is one (a stripped ELF has 0). */
    if (e_shnum > 0 && !ps3dk_has_len(length, e_shoff, e_shnum * e_shentsize)) {
        ps3dk_refuse(path, "ELF section header table (e_shoff + e_shnum) lies outside the file");
    }
    /* Every program header entry that carries file data must have its extent
     * inside the file: make_self copies every segment. */
    {
        int64_t i;
        for (i = 0; i < e_phnum; i++) {
            const unsigned char *ph = data + e_phoff + i * e_phentsize;
            int64_t p_filesz = PS3DK_U64(ph + 0x20);
            int64_t p_offset = PS3DK_U64(ph + 0x08);
            if (p_filesz != 0 && !ps3dk_has_len(length, p_offset, p_filesz)) {
                ps3dk_refuse(path, "ELF program header entry (p_offset + p_filesz) lies outside the file");
            }
        }
    }
    #undef PS3DK_U16
    #undef PS3DK_U32
    #undef PS3DK_U64
}

#endif /* PS3DK_HOST_INPUT_CHECK_H */
