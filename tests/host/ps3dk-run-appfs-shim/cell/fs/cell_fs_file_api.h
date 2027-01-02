/* The part of <cell/fs/cell_fs_file_api.h> that ps3dk_run_appfs.c uses, for the Linux host test. */
#pragma once
#include <stdint.h>
#include <time.h>
typedef int CellFsErrno;
typedef int CellFsMode;
typedef struct {
    CellFsMode st_mode;
    int st_uid, st_gid;
    time_t st_atime_, st_mtime_, st_ctime_;
    uint64_t st_size, st_blksize;
} CellFsStat;
typedef struct { uint8_t d_type, d_namlen; char d_name[256]; } CellFsDirent;
#define CELL_FS_SUCCEEDED 0
#define CELL_FS_O_CREAT   000100
#define CELL_FS_O_TRUNC   001000
#define CELL_FS_O_RDONLY  0
#define CELL_FS_O_WRONLY  1
#define CELL_FS_S_IFDIR   0040000
#define CELL_FS_S_IFREG   0100000
#define CELL_FS_TYPE_DIRECTORY 1
#define CELL_FS_TYPE_REGULAR   2
#define CELL_FS_ENOENT  ((int)0x80010006)
#define CELL_FS_EINVAL  ((int)0x80010002)
#define CELL_FS_EBADF   ((int)0x8001002a)
#define CELL_FS_EIO     ((int)0x8001002b)
#define CELL_FS_EISDIR  ((int)0x80010012)
#define CELL_FS_ENOTDIR ((int)0x8001002e)
#define CELL_FS_EMFILE  ((int)0x80010027)
#define CELL_FS_EROFS   ((int)0x80010026)
