# sample-sprx-static-objects

A C++ module with static objects, and a program that loads it.  The module is
built with `ps3_add_prx(... RUNTIME)`:

- The constructors of `first` and `second` run before `module_start`.
- What `atexit` registered and the destructors run after `module_stop`, last
  registered first.

Use `RUNTIME` for a module with static C++ objects, or one that calls
`atexit`. Leave it out otherwise: the module is smaller without it. It does
not add exceptions, iostreams or the heap; those need TLS, which a module does
not have.

Expected output: one `STATOBJ PASS` line per check, then `STATOBJ_ALL_PASS`.
A `.self` loads `static_objects.sprx`; a `.fake.self` needs
`static_objects.fake.sprx`.
