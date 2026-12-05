# Label retirement under a CALLed command segment

Question: once a label written after a CALLed command
segment is visible to the CPU, have the segment and everything it read
retired, so the slot can be rewritten?

The main ring holds `CALL <segment>` followed by a label write with a value
unique to that use. A segment is an external command buffer in RSX-visible
main memory. It draws instanced quads with the frequency divider: four
instance-row attributes (9 to 12, F32 x4, stride 64, main memory, DIVIDE by
the mesh vertex count), mesh attributes in MODULO, and one indexed draw per
chunk of four instances from a replicated index buffer in local memory. It
ends in RETURN and never JUMPs or CALLs back into the ring. Two slots, A and
B, alternate each frame.

Variants, one image each (`RETIRE_ARM` and `RETIRE_LABEL` at configure time):

| Variant | Label | Behaviour |
|---|---|---|
| `tex-pos`, `be-pos` | texture, back-end | the CPU poisons the slot as soon as it has observed the use's label |
| `tex-neg`, `be-neg` | texture, back-end | the CPU poisons the slot before the label is visible |
| `ctl` | texture | detector control: the GPU waits on a gate before the CALL, the CPU poisons the rows, then releases it; every frame must show corruption |

Ordering: after the use label the GPU stream holds only a wait on a release
label. The idle, the frame copy and its completion label follow that wait,
and the CPU writes the release label only after its poison step, so nothing
can drain the reads between the label and the poisoning. The receipt records,
per run, how many frames had their copy still pending when the poison
finished.

Poison: the segment words become a command that clears the surface to a
fixed colour followed by header/data pairs for a method that does not exist;
guard RETURN words follow the segment area. Mesh rows become 1e9, the
replicated index words point far from the mesh, and the instance rows (64
bytes: place, colour, mul, add) become a four-times-screen quad in the poison
colour.

Every frame is compared pixel by pixel with `source/retire_model.h`, outside
a one-pixel band around quad edges. Every label wait has a two-second
deadline. The FIFO-wrap wait inside the emit calls has none; a stall there
ends in the harness timeout, which is not test evidence.

Reading the result:

- A negative arm with no corruption and no hang is UNEXERCISED, not a pass.
- A clean positive arm supports only this configuration: this GPU stream, one
  ring, two slots, this label kind and these buffer locations.

Measured on a console (retail PS3 slim, 2026-12-05, 3000 frames each):

| Variant | Result | Bad frames |
|---|---|---|
| `tex-pos`, `be-pos` | POSITIVE-CLEAN | 0 |
| `tex-neg-data`, `be-neg-data` | NEGATIVE-CORRUPTION-OBSERVED | 2997, 3000 |
| `ctl`, `ctl-data`, `ctl-seg-pre` | DETECTOR-OK | 3000 |
| `ctl-seg` | DETECTOR-WEAK | 5 |
| `tex-neg`, `be-neg` | not yet run on a console | |

So on that console, once a label written after a CALLed segment was visible
to the CPU, the segment and everything it read had retired, for both label
kinds. `ctl-seg`, which patches payload words in place while the GPU waits
at the gate before the CALL, almost never saw the patch, while patching
before the segment is published (`ctl-seg-pre`) was seen every frame: an
in-place payload patch is not a working detector on hardware. In RPCS3 the
positive arms reported 3 bad frames each and `tex-neg`/`be-neg` stopped the
emulated RSX; neither matches the console.

Build: configure once per variant, for example
`cmake -S . -B build-tex-pos -DRETIRE_ARM=pos -DRETIRE_LABEL=texture -DCMAKE_TOOLCHAIN_FILE=...`.
`RETIRE_FRAMES` defaults to 3000.
