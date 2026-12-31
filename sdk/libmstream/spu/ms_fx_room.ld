/* Linked into the workers with effects: the effects of an application run on the stack that is left
 * behind the program (docs/sdk/libmstream.md says how much).  Static data that grows takes it away.
 * Little is left to take: the SPURS task with effects ends 18048 bytes before the end of the local
 * store, 1664 above this limit (the thread: 28352).  A change that adds code or data there needs to
 * free room first. */
ASSERT(_end <= 0x40000 - 16384, "libmstream: less than 16 KiB behind the worker with effects; its effects need that as stack")
