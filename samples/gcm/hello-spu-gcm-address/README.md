# hello-spu-gcm-address

The SPU GCM address helpers of `<cell/gcm_spu.h>`, checked against the PPU's
own `cellGcm*` answers.

## What it does

1. **Setup.** The PPU initialises GCM with no display and maps the
   main-memory report area (16 MB at IO offset 0x0E000000) and the notify
   megabyte (IO offset 0x0F100000), unless they are already mapped.
2. **Inputs.** An SPU thread receives:
   - the `eaAddress` table of `cellGcmGetOffsetTable`, which it DMAs into
     local storage;
   - the label base and the local report base;
   - the local memory range;
   - 24 probe addresses.
3. **Address checks.** The SPU computes each address with the helpers, and
   the PPU compares it with its own answer:

   | SPU helper | Inputs | PPU comparison |
   |---|---|---|
   | `cellGcmSpuGetLabelAddress` | all 256 labels | `cellGcmGetLabelAddress` |
   | `cellGcmSpuGetNotifyDataAddress` | the 8 notify records | `cellGcmGetNotifyDataAddress` |
   | `cellGcmSpuGetReportDataAddressLocation` | 256 local and 256 main reports | `cellGcmGetReportDataAddressLocation` |
   | `cellGcmSpuAddressToOffset` | the 24 probes: local memory, the command buffer, mapped main memory and unmapped addresses | `cellGcmAddressToOffset`, return code included |

4. **DMA check.** The SPU reads one label with the parameters of
   `cellGcmSpuGetDmaGetVecUint4Ls`, and writes another with
   `cellGcmSpuGetDmaPutVecUint4Ls`.

The SPU group is finished by `hello-ppu-gcm-fp16-helpers`' `spu_finish.h`
(host-tested by `tests/sdk/gcm-fp16-sample-spu-test.sh`): join, exit status,
then release only once the group is known stopped; a failed destroy or image
close fails the run.

It prints `SPU_GCM_ADDR_OK`, or `SPU_GCM_ADDR_FAIL` with the first mismatches.

## Notes

- **Duplicate mappings.** `cellGcmSpuAddressToOffset` only holds the IO->EA
  table. Where an effective address is mapped at several IO offsets, it
  returns the lowest one.
- **Unmapped main reports.** A main-memory report or notify record whose IO
  megabyte is unmapped has no address. The helpers return 0 for it, while the
  PPU forms return an address computed from the unmapped entry. The sample
  maps the whole report area, so every index it checks has a defined answer.

## Status

Retail PS3 and RPCS3 (2026-12-06): `SPU_GCM_ADDR_OK`, with 0 mismatches over
256 labels, 8 notify records, 512 reports and 24 probes. Of the probes, 17
were converted and 7 refused. The DMA get and put both matched.
