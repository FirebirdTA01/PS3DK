# System V IPC (`sys/ipc.h`, `sys/shm.h`)

`#include <sys/shm.h>`, in `librt` (linked by default). PPU only.

lv2 has no System V IPC: no shared-memory segments, message queues or
semaphore sets that other processes can attach to by key. These headers exist
so code written for System V builds unchanged and finds out at run time, with
an error it can test for, that the facility is missing.

## What you get

| Call | Result |
|---|---|
| `ftok(path, id)` | a key made from the path and `id`: the same path and `id` always give the same key, and a missing file fails with its `stat` error (`ENOENT`) |
| `shmget`, `shmdt`, `shmctl` | -1, `ENOSYS` |
| `shmat` | `(void *)-1`, `ENOSYS` |

lv2 reports no inode numbers, so `ftok` cannot key on the file itself. It
hashes the path instead (FNV-1a, low 24 bits) and puts `id`'s low byte on top.
As a result, two different paths to one file give different keys. The key is
never `IPC_PRIVATE` (0) or -1.

The types and constants (`key_t`, `struct ipc_perm`, `struct shmid_ds`,
`IPC_CREAT`, `IPC_EXCL`, `IPC_NOWAIT`, `IPC_PRIVATE`, `IPC_RMID`, `IPC_SET`,
`IPC_STAT`, `SHM_RDONLY`, `SHM_RND`, `SHMLBA`) are declared so that code using
them compiles.

## What to use instead

- **Memory shared between threads:** a process's threads already share all
  of its memory. Allocate the block with `malloc`, or with `mmap` from
  `sys/mman.h` for page-aligned blocks.
- **Memory shared with the SPUs:** SPUs reach main memory by DMA, through
  ordinary addresses.
- **Waiting and signalling:** lv2's event queues, event flags, semaphores
  and mutexes (`sys/event.h`, `sys/synchronization.h`), or `pthread`.

## When to use it

Use it for code being ported that has a System V path behind a run-time
check, where the `ENOSYS` lets it take its other path. Leave it off for new
code: there is nothing behind these calls.

## Sample

`samples/lv2/hello-ppu-shm` checks that `ftok` is stable and changes with the
path and `id`, that a missing file fails with `ENOENT`, and that each shared-memory
call reports `ENOSYS`. It prints `SHM_OK`.
