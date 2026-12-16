# sample-sprx-static-objects

A C++ module with static objects, and a program that loads it.  The module is
built with `ps3_add_prx(... RUNTIME)`:

- The constructors of `first` and `second` run before `module_start`.
- What `atexit` registered and the destructors run after `module_stop`, last
  registered first.
- If `module_stop` refuses (`SYS_PRX_STOP_FAIL`), the module goes on and its
  objects stay.  If `module_start` does not want the module to stay, they are
  destroyed before it is unloaded.

Use `RUNTIME` for a module with static C++ objects, or one that calls
`atexit`. Leave it out otherwise: the module is smaller without it. It does
not add exceptions, iostreams or the heap; those need TLS, which a module does
not have.

Expected output: one `STATOBJ PASS` line per check, then `STATOBJ_ALL_PASS`.
RPCS3 does not stop a module again that has refused once, so there the last
checks are left out (`STATOBJ SKIP second stop`).
A `.self` loads `static_objects.sprx`; a `.fake.self` needs
`static_objects.fake.sprx`.
