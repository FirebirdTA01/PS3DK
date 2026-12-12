/*! \file sys/stat.h
 \brief PSL1GHT override of newlib's <sys/stat.h>.

  PSL1GHT-owned shadow.  Pulls newlib's declarations via #include_next,
  then undefines the POSIX-2008-compat macros that otherwise rewrite
  `st_atime` / `st_mtime` / `st_ctime` into `st_atim.tv_sec` etc.
  wherever those tokens appear in subsequent source — including in
  unrelated structs (PSL1GHT's sysFSStat, the system's CellFsStat, any
  user-defined struct that happens to use the same member name).

  Rationale:
    - The platform ABI never defined these macros.
    - Newlib 4.4's unconditional #defines made it impossible to
      declare `st_atime` as a struct member without pragma gymnastics
      (see the original patches/psl1ght/0003 push_macro/pop_macro dance).
    - Undefining once, early, is cleaner than pragma-guarding every
      site.

  Impact on user code:
    - Nanosecond-precision access via `sb.st_atim.tv_sec` / `.tv_nsec`
      still works; those are real struct members.
    - `sb.st_atime` as a shortcut for `sb.st_atim.tv_sec` NO LONGER
      compiles.  Migrate to the full timespec form.  This matches the
      the platform ABI convention and POSIX.1-2017 guidance.

  The forward runs on every inclusion, outside the include guard (as
  stdarg.h does): every copy of this wrapper on the include path then
  chains on, and libc's header is always reached.  With the forward inside
  the guard, a second copy (the SDK's own build sees the source and the
  installed one) was skipped whole and libc's <sys/stat.h> never read.
*/
#include <cell/error.h>   /* CELL_OK */

#include_next <sys/stat.h>

#ifndef _PSL1GHT_SYS_STAT_H
#define _PSL1GHT_SYS_STAT_H

/* Defense-in-depth: the forward above must have reached libc's <sys/stat.h>.
   Gated on the PS3 PPU target macro (GCC-only build); excluded under __clang__
   (clangd cannot model the -isystem #include_next ordering). Inert under
   host/IDE. */
#if defined(__lv2ppu__) && !defined(__clang__) && !defined(_SYS_STAT_H)
# error "PS3DK <sys/stat.h> wrapper: real <sys/stat.h> not reached; check the include path for a libc <sys/stat.h>."
#endif

/* The PSL1GHT build mode (-mpsl1ght) keeps them: PSL1GHT code reads
   st.st_mtime and friends, which its toolchain's newlib had. */
#ifndef __PS3DK_PSL1GHT__
#ifdef st_atime
#undef st_atime
#endif
#ifdef st_mtime
#undef st_mtime
#endif
#ifdef st_ctime
#undef st_ctime
#endif
#endif

#endif /* _PSL1GHT_SYS_STAT_H */
