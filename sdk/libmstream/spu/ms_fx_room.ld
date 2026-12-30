/* Linked into the workers with effects: the effects of an application run on the stack that is left
 * behind the program (docs/sdk/libmstream.md says how much).  Static data that grows takes it away. */
ASSERT(_end <= 0x40000 - 16384, "libmstream: less than 16 KiB behind the worker with effects; its effects need that as stack")
