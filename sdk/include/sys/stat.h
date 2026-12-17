/*! \file sys/stat.h
 \brief PSL1GHT override of newlib's <sys/stat.h>.

  PSL1GHT-owned shadow.  Pulls newlib's declarations via #include_next.

  POSIX time macros:
    newlib defines `st_atime` / `st_mtime` / `st_ctime` as macros for
    `st_atim.tv_sec` etc., as POSIX.1-2008 and later require, so portable
    code such as `sb.st_mtime` compiles.  They stay defined.

    The platform records that use the same names as members (CellFsStat,
    CellSaveDataDirStat, CellSaveDataFileStat, sysFSStat) declare each one
    in an anonymous union with an `st_atim.tv_sec` spelling of the same
    bytes, so `st.st_mtime` reads the right field on them whether or not
    the macros are in effect; their layout is unchanged.

    Define PS3DK_NO_POSIX_STAT_TIME_MACROS before the first inclusion to
    have the wrapper remove the three macros (the behaviour of PS3DK
    0.38.31 and earlier); `struct stat` code must then use the timespec
    members (`sb.st_mtim.tv_sec`).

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

#include <sys/fs.h>

/* Defense-in-depth: the forward above must have reached libc's <sys/stat.h>.
   Gated on the PS3 PPU target macro (GCC-only build); excluded under __clang__
   (clangd cannot model the -isystem #include_next ordering). Inert under
   host/IDE. */
#if defined(__lv2ppu__) && !defined(__clang__) && !defined(_SYS_STAT_H)
# error "PS3DK <sys/stat.h> wrapper: real <sys/stat.h> not reached; check the include path for a libc <sys/stat.h>."
#endif

#ifdef PS3DK_NO_POSIX_STAT_TIME_MACROS
# undef st_atime
# undef st_mtime
# undef st_ctime
#endif

#endif /* _PSL1GHT_SYS_STAT_H */

/* Outside the guard, like the forward above: an older installed copy of this
   wrapper defines the same guard, and a definition inside it would be
   skipped when that copy is reached first on the include path. */
#ifndef S_IFWHT
# define S_IFWHT 0160000
#endif
