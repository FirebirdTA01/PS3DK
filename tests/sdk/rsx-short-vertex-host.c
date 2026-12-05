/*
 * Host check for the rsx-legacy short-vertex emitters: rsxDrawVertex2s,
 * rsxDrawVertex4s and rsxDrawVertexScaled4s pack two s16 components per
 * word, low half first.  A negative component must stay in its own half
 * (it used to sign-extend over the other one).  rsxDrawVertex4ub packs
 * four bytes, v[0] lowest, including a top byte >= 0x80 (unsigned shifts).
 * Exit status: failures.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <rsx/commands.h>

/* System calls the legacy objects reference (none of them run here). */
static gcmControlRegister g_ctrl;
gcmControlRegister *gcmGetControlRegister(void) { return &g_ctrl; }
s32 gcmAddressToOffset(const void *address, u32 *offset) { (void)address; *offset = 0u; return 0; }

static int failures;

static void expect(const char *what, const uint32_t *got, const uint32_t *want, unsigned n)
{
    int ok = memcmp(got, want, n * sizeof(uint32_t)) == 0;
    printf("  %s %s:", ok ? "PASS" : "FAIL", what);
    for (unsigned i = 0; i < n; ++i)
        printf(" %08x%s%08x", (unsigned)got[i], ok ? "=" : "/", (unsigned)want[i]);
    printf("\n");
    if (!ok)
        ++failures;
}

static uint32_t buf[64];
static gcmContextData ctx;

static uint32_t *start(void)
{
    memset(buf, 0, sizeof buf);
    ctx.begin = buf;
    ctx.current = buf;
    ctx.end = buf + 64;
    ctx.callback = 0;
    return buf;
}

int main(void)
{
    const s16 neg2[2] = { -2, 5 }, pos2[2] = { 2, 5 }, both2[2] = { -1, -32768 };
    const s16 neg4[4] = { -1, -2, -3, -4 }, mix4[4] = { -5, 6, 32767, -32768 };

    uint32_t *w = start();
    rsxDrawVertex2s(&ctx, 3, neg2);
    expect("2s {-2,5}", w + 1, (const uint32_t[]){ 0x0005fffeu }, 1);
    w = start();
    rsxDrawVertex2s(&ctx, 3, pos2);
    expect("2s {2,5}", w + 1, (const uint32_t[]){ 0x00050002u }, 1);
    w = start();
    rsxDrawVertex2s(&ctx, 3, both2);
    expect("2s {-1,-32768}", w + 1, (const uint32_t[]){ 0x8000ffffu }, 1);

    w = start();
    rsxDrawVertex4s(&ctx, 1, neg4);
    expect("4s {-1,-2,-3,-4}", w + 1, (const uint32_t[]){ 0xfffeffffu, 0xfffcfffdu }, 2);
    w = start();
    rsxDrawVertex4s(&ctx, 1, mix4);
    expect("4s {-5,6,32767,-32768}", w + 1, (const uint32_t[]){ 0x0006fffbu, 0x80007fffu }, 2);

    w = start();
    rsxDrawVertexScaled4s(&ctx, 2, neg4);
    expect("scaled4s {-1,-2,-3,-4}", w + 1, (const uint32_t[]){ 0xfffeffffu, 0xfffcfffdu }, 2);
    w = start();
    rsxDrawVertexScaled4s(&ctx, 2, mix4);
    expect("scaled4s {-5,6,32767,-32768}", w + 1, (const uint32_t[]){ 0x0006fffbu, 0x80007fffu }, 2);

    const u8 ub[4] = { 0x11, 0x22, 0x33, 0xf4 };
    w = start();
    rsxDrawVertex4ub(&ctx, 7, ub);
    expect("4ub {0x11,0x22,0x33,0xf4}", w + 1, (const uint32_t[]){ 0xf4332211u }, 1);

    printf("rsx-short-vertex: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
