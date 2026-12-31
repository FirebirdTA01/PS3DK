/* Only linked with --wrap=sysProcessExit and --wrap=sys_process_exit.
 * The SDK inline function uses the first spelling. A direct import may
 * use the second. Both name the same system function. */
extern void __real_sysProcessExit(int status) __attribute__((noreturn));
extern void ps3dk_run_before_exit(int status);

/* Keep the one call to the system import visible in optimized ELFs. */
__attribute__((noinline)) void __wrap_sysProcessExit(int status)
{
    ps3dk_run_before_exit(status);
    __real_sysProcessExit(status);
}

void __wrap_sys_process_exit(int status)
{
    __wrap_sysProcessExit(status);
}
