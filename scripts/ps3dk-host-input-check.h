/* ps3dk-host-input-check.h — input validation for the PSL1GHT host tools
 *
 * PS3DK addition (t_9ff3a3f6).  Not part of PSL1GHT: this header is included
 * by the build-tree copies that scripts/gen-*-source.sh emit, never by the
 * vendored source.  It gives package_finalize, make_self and fself one place to
 * check the file they are given before any header field is used as an offset or
 * a length.  The check is deliberately small: it refuses a file that is too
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
 * the file is known to be bad, before anything is written back. */
static void ps3dk_refuse(const char *what, const char *path) {
    fprintf(stderr, "ps3dk: refusing %s: %s\n", what, path);
    exit(1);
}

/* Read the whole file into *data (malloc'd) and return its length, or exit 1.
 * Returns the byte count on success.  *data is only set on success.  A missing,
 * empty, unreadable or short-read file is refused here, so a caller never sees a
 * NULL buffer or a partial read. */
static int64_t ps3dk_read_file(const char *path, unsigned char **data) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "ps3dk: cannot read %s: %s\n", path, strerror(errno));
        exit(1);
    }
    if (fseek(f, 0, SEEK_END) != 0) { ps3dk_refuse("cannot seek", path); }
    long end = ftell(f);
    if (end < 0) { ps3dk_refuse("cannot measure length", path); }
    if (end == 0) { ps3dk_refuse("file is empty", path); }
    if (fseek(f, 0, SEEK_SET) != 0) { ps3dk_refuse("cannot rewind", path); }
    unsigned char *buf = (unsigned char *)malloc((size_t)end);
    if (!buf) { ps3dk_refuse("out of memory", path); }
    size_t got = fread(buf, 1, (size_t)end, f);
    fclose(f);
    if ((int64_t)got != (int64_t)end) { ps3dk_refuse("short read", path); }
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
 * `data` points at the first byte of the file and `length` is its size.  We
 * refuse a file that is too short for its own headers; we do not write a full
 * ELF validator.  Checks, all in 64 bits and by subtraction:
 *   - the ELF magic (0x7f 'E' 'L' 'F');
 *   - the file header (e_ehsize bytes at 0) is inside the file;
 *   - the program header table (e_phoff, e_phnum * e_phentsize) is inside;
 *   - the section header table (e_shoff, e_shnum * e_shentsize) is inside, but
 *     only when e_shnum is not 0 — a stripped ELF with no sections must pass;
 *   - every PT_LOAD program header's p_offset + p_filesz is inside the file.
 *
 * The caller passes the values it already read; this only bounds-checks them
 * against `length`.  `is_elf` is set to 1 when the magic is present.
 *
 * All three tools take an ELF64 input, so a file that is too short to hold an
 * ELF64 file header, or whose magic is not ELF, is refused here: that is the
 * "too short for its own headers" refusal, not a full ELF validation. */
static void ps3dk_check_elf(const unsigned char *data, int64_t length,
                            int *is_elf) {
    if (is_elf) { *is_elf = 0; }
    if (length < 64) {
        ps3dk_refuse("file is shorter than an ELF64 file header", "(elf)");
    }
    if (!(data[0] == 0x7f && data[1] == 'E' && data[2] == 'L' && data[3] == 'F')) {
        ps3dk_refuse("file is not an ELF (bad magic)", "(elf)");
    }
    if (is_elf) { *is_elf = 1; }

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
    int64_t e_shnum    = PS3DK_U16(data + 0x40);
    int64_t e_shentsize= PS3DK_U16(data + 0x3A);

    /* The file header itself must be inside the file. */
    if (e_ehsize <= 0 || !ps3dk_has_len(length, 0, e_ehsize)) {
        ps3dk_refuse("ELF file header (e_ehsize) lies outside the file", "(elf)");
    }
    /* The program header table must be inside the file. */
    if (e_phnum > 0 && !ps3dk_has_len(length, e_phoff, e_phnum * e_phentsize)) {
        ps3dk_refuse("ELF program header table (e_phoff + e_phnum) lies outside the file", "(elf)");
    }
    /* The section header table, only when there is one (a stripped ELF has 0). */
    if (e_shnum > 0 && !ps3dk_has_len(length, e_shoff, e_shnum * e_shentsize)) {
        ps3dk_refuse("ELF section header table (e_shoff + e_shnum) lies outside the file", "(elf)");
    }
    /* Every PT_LOAD (type 1) program header's extent must be inside the file. */
    {
        int64_t i;
        for (i = 0; i < e_phnum; i++) {
            const unsigned char *ph = data + e_phoff + i * e_phentsize;
            int64_t p_type = PS3DK_U32(ph + 0x00);
            int64_t p_offset = PS3DK_U64(ph + 0x08);
            int64_t p_filesz = PS3DK_U64(ph + 0x20);
            if (p_type == 1 && !ps3dk_has_len(length, p_offset, p_filesz)) {
                ps3dk_refuse("ELF PT_LOAD segment (p_offset + p_filesz) lies outside the file", "(elf)");
            }
        }
    }
    #undef PS3DK_U16
    #undef PS3DK_U32
    #undef PS3DK_U64
}

#endif /* PS3DK_HOST_INPUT_CHECK_H */
