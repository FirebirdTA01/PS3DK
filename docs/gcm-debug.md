# Debug-checked GCM commands (`CELL_GCM_DEBUG`, `libgcm_cmddbg.a`)

An application built with `CELL_GCM_DEBUG` defined, and linked against
`libgcm_cmddbg.a` instead of `libgcm_cmd.a`, has every GPU command packet
checked as it is written. A packet that breaks a rule is reported, and the
program carries on.

## Turning it on

```c
#define CELL_GCM_DEBUG      /* or -DCELL_GCM_DEBUG on every compile line */
#include <cell/gcm.h>

static void on_bad_packet(uint32_t *cmd)      /* optional */
{
    printf("bad GCM packet, header 0x%08x\n", cmd ? cmd[0] : 0);
}

int main(void)
{
    gCellGcmDebugCheckCallback = on_bad_packet;   /* before other threads start */
    cellGcmDebugCheckEnable(1);                   /* checking starts disabled */
    /* ... */
}
```

To link, use `-lgcm_cmddbg` in place of `-lgcm_cmd`. With the CMake helpers,
put `gcm_cmddbg` where the target lists `gcm_cmd`.

**Drop `-lrsx` from the link line,** or at least place `-lgcm_cmddbg` before
it. `librsx.a` carries its own copies of the rsx-legacy emitters
(`rsxDrawVertexBegin` and others, and `rsxMemalign`), built without
checks. If it comes first, the commands that go through those emitters run
unchecked and nothing warns you. `libgcm_cmddbg.a` provides all of them.

Every source file that writes GCM commands must be built with the define.
The commands are inline functions, so the check is compiled into the
caller.

## What happens

- **A completed packet** (a method header and its words) is checked once,
  when it has been written.
- **A failed rule** calls `gCellGcmDebugCheckCallback` with the packet's
  first word. When that pointer is null, one line is printed instead:
  `GCM_DEBUG rule=<rule> method=0x.... value=0x........`. The call then
  returns. Nothing aborts, and the command buffer is never changed.
- **`cellGcmDebugFinish(context)`** re-checks the context's buffer from
  `begin` to `current`. Its lines are labelled `GCM_DEBUG finish`. It then
  calls `gCellGcmDebugCallback`, if that is set.
- **`cellGcmDebugCheck(cmd)`** checks one packet you point it at. It must be
  a complete packet in memory you own.
- **`cellGcmDebugTextureCheck(cmd, texture, border)`** checks a texture
  description before you set it.

## What is checked

- Every packet: the count fits the words written, and the header is a
  method rather than reserved bits. Jump, call and return words end a scan,
  and their targets are not followed.
- Field rules, where a value is enumerated or a field's width is known:
  - the draw primitive;
  - the vertex attribute format (size, type);
  - the texture format word (location, dimension, mipmap count).
- Texture descriptions:
  - location local or main;
  - dimension 1 to 3;
  - non-zero sizes;
  - depth and pitch fit their fields;
  - the mipmap count fits the field and the chain;
  - cube maps square.
- Commands with no rules, and all commands on the other subchannels
  (transfers, 2D), are accepted and counted, never reported. The checker
  assumes the standard subchannel setup made by `cellGcmInit`; a program
  that binds another object class to a subchannel is outside its coverage.

## When to use it, and when not

- **Use it** while developing, or when the GPU hangs or renders wrongly and
  you suspect a bad command. It points at the packet and the rule.
- **Leave it off** for release builds, performance measurements (perf-ab
  runs) and frame-time work.
- **Cost:** not measured on hardware. Every packet costs a function call
  plus a scan of its words, and `cellGcmDebugFinish` re-scans the whole used
  buffer each time it is called. The debug archive is about 370 KB per data
  model.
- **It does not make invalid commands safe.** A reported packet has still
  been written and will still reach the GPU, so fix the cause.

## Threads

- Checking may run on several threads at once, each with its own context.
- `cellGcmDebugCheckEnable` may be called at any time.
- Assign `gCellGcmDebugCheckCallback` and `gCellGcmDebugCallback` only
  before any thread uses the checker, or after all such threads have
  stopped. Changing them while checks run is a data race.
- A callback that issues GCM commands, or calls the checker, does not
  recurse; those inner calls are not checked.
