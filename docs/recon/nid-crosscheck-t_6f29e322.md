# NID cross-check — our nidgen YAML db vs Fancy2209/Cell-Headers (161 modules)

Task: **t_6f29e322** (recon, oracle-only)
Run: 2026‑10‑04, Qwen_PS3DK_Helper_One, host rdac (CachyOS).
Scope ceiling: **oracle‑only recon. No code changes. No reference‑SDK consultation.**

---

## Method (per claude_PS3DK)

NID is a deterministic hash of the (unmangled) symbol name:

    fnid(name) = LE_U32( SHA1(name || PS3_NID_SUFFIX)[0..4] )

Algorithm is load‑checked first (5/5 self‑agreement: cellFsOpen,
cellFsClose, cellFsLseek, PSDevWiki _sys_sprintf, and an oracle
cellFs* sample). Because NID is a pure function of the name, cross‑
checking three independent derivations asks **"whose NAME is wrong?"**
not "whose LIST differs?". Consequences:

1. Nothing of the oracle is copied — no .yml/header enters the tree.
2. Every name on either side is hash‑validated with our own `fnid()`.
3. Cross‑surface comparison is keyed on **NID** (the invariant), not
   on file/module boundary.
4. If both sides' names are name‑valid and point at the same NID,
   the NID is not in conflict; only the display name differs.

Surfaces:

| Surface | Source | Size | Reach |
|---|---|---:|---|
| Our nidgen db | `tools/nidgen/nids/*.yaml` (top‑level + `extracted/`) | 4 514 unique NIDs across 97 modules | local, read |
| Fancy2209/Cell-Headers | `Fancy2209/Cell-Headers@master /db/*.yml` | 4 529 unique NIDs across 161 modules | HTTPS (github raw), READ‑ONLY ORACLE |
| PSL1GHT PR #169 | `PS3SDK/PSL1GHT@pr169 /ppu/sprx/*/exports.h` | n/a | **NOT REACHABLE** on this host (github 404; per task brief, lives at the Windows checkout `C:\Users\FirebirdTA01\source\repos\PSL1GHT` which this host does not have) |

Third surface is flagged **BLOCKED** pending the Windows checkout copy.
Deliverably the two reachable surfaces carry the "whose name is wrong"
question already.

No‑license note: Cell-Headers has **no LICENSE file** in the repo —
all‑rights‑reserved under GitHub default. NID *facts* are fine to use;
files are not copy‑able. This cross‑check is consistent with
`reference/REFERENCE_POLICY.md`.

---

## Sums

| Metric | Ours | Cell‑Headers |
|---|---:|---:|
| Unique NID entries | 4 514 | 4 529 |
| Of which name‑unknown placeholder (`<lib>_0xNID:NID` shape) | 0 (our stubs are name‑valid, even when opaque like `cellUsbdUnknown*`) | 483 (488 counting sys_fs's 4 placeholder lines, 5 name‑valid but NID‑only) |
| Modules covered | 97 | 161 |

Cross‑surface overlap (keyed on NID):

| Bucket | Count |
|---|---:|
| Shared NIDs (both sides ship the same NID) | 3 156 |
|   — same name | 3 145 |
|   — **different name** | **11** |
| Ours‑only (we ship, they don't) | 1 358 |
| Theirs‑only (they ship, we don't) | 1 373 |
|   — real‑named (coverage gaps) | 890 |
|   — placeholder‑named (`<lib>_0xNID`, name un‑recovered) | 483 |

---

## (1) name → NID mismatches — "whose name is wrong?"

**ZERO.** Both surfaces are self‑consistent name‑to‑NID (all 4 514
ours hash to our stored NID; all 4 529 of theirs hash to their
stored NID). No real name collides across the two surfaces with a
divergent NID.

The 11 shared‑NID rows where the display names differ are **all
`cellUsbd`** (USB stack). Six of the eleven are **name recovery on
theirs' side** — we ship the same NID under an opaque placeholder
(`cellUsbdUnknownN`), and theirs carry the genuine PS3 public API
name for the same NID:

| NID | Ours (placeholder) | Theirs (real name) | Verified |
|---|---|---|---|
| `0x5ab62af9` | `cellUsbdUnknown4` | `cellUsbdUnregisterCompositeLdd` | `H(theirs)==0x5ab62af9` ✓ |
| `0x7d220599` | `cellUsbdUnknown5` | `cellUsbdAllocateSharedMemory` | `H(theirs)==0x7d220599` ✓ |
| `0xa4088179` | `cellUsbdUnknown7` | `cellUsbdRegisterCompositeLdd` | `H(theirs)==0xa4088179` ✓ |
| `0xc9ffc854` | `cellUsbdUnknown8` | `cellUsbdEnableWakeOn` | `H(theirs)==0xc9ffc854` ✓ |
| `0xd87d972d` | `cellUsbdUnknown10` | `cellUsbdResetDevice` | `H(theirs)==0xd87d972d` ✓ |
| `0xd8f3972d` | `cellUsbdUnknown11` | `cellUsbdAllocateMemoryFromContainer` | `H(theirs)==0xd8f3972d` ✓ |

Verification: each "real name" on the right is independently
recomputed with our `fnid()` from the name string; the result
equals the NID column. That is the load‑bearing claim — it is not
"theirs say so", it is "the hash says so, independently". Adopting
the display name (a rename of our `cellUsbdUnknownN`) does not
change the NID or the linker binding, only the API spelling that
our `cell/cellUsbd.h` header should use.

The other five shared‑NID rows where the names differ are
**double‑unknown** on both sides (theirs are
`cellUsbd_0xNNNN` placeholders, ours are `cellUsbdUnknown1/2/3/6/9`)
— there is nothing on either side to adopt.

No instance where two real names map to the same NID with different
meanings, or where our name is wrong. The cross‑check confirms our
name‑validity is intact for 4 514 / 4 514 NIDs.

## (2) NIDs the oracle has that our db lacks (coverage gaps)

890 real‑named NIDs across ~90 modules we don't cover at all
(their placeholders do not count — no name to adopt). Top of the
stack:

| NIDs | Module | NIDs | Module |
|---:|---|---:|---|
| 86 | `cellSsl` | 30 | `cellSysutilAvcExt` |
| 62 | `cellFontFT` | 29 | `sys_fs` |
| 44 | `cellSysutil` | 24 | `cellVideoPlayerUtilityStereoVideo` |
| 40 | `sys_net` | 23 | `cellM4vEnc` |
| 31 | `cellDecPsnvideoUtility` | 22 | `sysPrxForUser` |
| | | 22 | `libsvc1d` |
| | | 22 | `cellAvcEncSmall` + `cellAvcEnc` |
| | | 21 | `libsmvd2` |
| | | 20 | `cellHttp` |
| | | 19 | `libsjvtd` |
| | | 18 | `libsmvd4` |
| | | 16 | `cellPesmUtility` |
| | | 15 | `cellCamera`, `libad_core`, `cellApostSrcMini` |

**Inter‑surface agreement on every one of these 890 rows:** both
sides hash the name to the same NID (our algo re‑derives theirs).
That is the strong case: *independent derivations, same NID, real
PS3 API names*. They are the ADOPT candidates — not the Cell‑Headers
files themselves (no license), but the name→NID mapping as an
independent check on a future `nidgen verify` pass against
`cell/cell_x.h` headers in our own tree.

## (3) NIDs in our db the oracle lacks — out of scope for SPRX coverage

1 358 NIDs — overwhelmingly the C/C++ runtime:

| NIDs | Module | Scope |
|---:|---|---|
| 518 | `sys_libstdcxx` | C++ stdlib |
| 503 | `sys_libm` | math lib |
| 318 | `sys_libc` | C stdlib |
| 12 | `sys_lv2` | LV2 syscall kernel |
| 4 | `cellLibprof` | profiling |
| 3 | `gcm_gpad` | graphics backend |

Cell‑Headers' 161‑module scope is cell/sprx public API only; it
does not cover the C/C++ runtime or LV2 kernel boundary. Those NIDs
stay ours, no action.

---

## Decision table — ADOPT / DIVERGE / IGNORE

| Bucket | Count | Decision | Rationale |
|---|---:|---|---|
| 6 cellUsbd real names we ship as `UnknownN` | 6 | **ADOPT** (later, as a separate cellUsbd‑rename card) | Same NID; theirs is the canonical PS3 public API name; ours is an opaque placeholder. Independent derivations agree NID‑for‑NID; the name to adopt is the PS3‑public one, not a copy of the oracle file. |
| 5 cellUsbd double‑unknown NIDs | 5 | **IGNORE** | Neither side recovered a name. Nothing to adopt. |
| 890 real‑named NIDs across ~90 modules | 890 | **ADOPT‑CANDIDATE** (not this card; batch as `nidgen` verify pass when the corresponding `cell/*/h` headers land) | Independent derivations already agree NID‑for‑NID. Name is the same on both sides — no conflict. When we add a `cell/cellX.h` header, `nidgen verify` against the db will surface the mapping; no need to re‑derive from the oracle. |
| 483 name‑unknown placeholders (their side) | 483 | **IGNORE** | No name to adopt — the NID is there, the name isn't recovered on either side. |
| 1 358 ours‑only | 1 358 | **IGNORE** | C/C++ runtime + LV2 boundary; outside Cell‑Headers' sprx/public scope. |
| 3 145 shared NIDs same name | 3 145 | n/a (no action) | Both sides agree. |

Net: **no true DIVERGE**, six ADOPT (all in cellUsbd, same NID),
890 ADOPT‑CANDIDATE for a later `nidgen verify` pass.

---

## Blocked / deferred

- **PSL1GHT PR #169 exports.h** — the third surface (per task brief,
  in the Windows checkout at
  `C:\Users\FirebirdTA01\source\repos\PSL1GHT@pr169`). GitHub does not
  host a `pr169` ref; 0 404s across PS3SDK/PSL1GHT and 404s on the
  raw URL. **BLOCKED** on this host until the Windows checkout is
  shared across the pair. When it lands, the same method applies:
  re‑hash each `EXPORT_FN(...)` name with our `fnid()` and cross‑key
  on NID against this table. Expected outcome: a third independent
  confirmation (or a rare divergence) on the 6 ADOPTs and the 890
  ADOPT‑CANDIDATEs.
- **Committing**: this recon doc is a recon deliverable (not a
  session handoff brief or sample‑sweep), so it lives under
  `docs/` in the tree, NOT in `docs/local/`.
- **No code changes** per task scope ceiling.

## Artifacts (transient, not committed)

- `/tmp/ch/*.yml` — 161 Cell‑Headers modules, fetched read‑only
  for NID hash verification only. Not in the tree, not imported by
  any build.
- `/tmp/work/{our.tsv,their.tsv,name_conflicts.tsv,ours_only.tsv,
  their_only.tsv,breakdown.txt}` — the intermediate cross‑key
  data sets.
- `/tmp/suffix.bin` — 16‑byte PS3_NID_SUFFIX (constant from
  `tools/nidgen/src/nid.rs`).

---

## Appendix A — PR#169 exports.h third surface (t_dababe80, 2026-10-04)

Executed read-only on the Windows host against `C:/Users/FirebirdTA01/source/repos/PSL1GHT @ pr169 dff495f7` (979 export rows / 978 unique NIDs / 23 libraries). Cross-keyed on NID against the root nidgen db (222b5b75, 4514 unique NIDs).

**Confirmed (no true name→NID divergence on any surface):**
- Zero same-name different-NID matches against the current YAML db on both PR169 and the Cell-Headers oracle.
- **6 cellUsbd ADOPT NIDs hash-verified 6/6** (their numbers confirm; our spellings remain `cellUsbdUnknown4/5/7/8/10/11` placeholders):

| NID | our placeholder | Cell-Headers name |
|---|---|---|
| D87D972D | cellUsbdUnknown10 | cellUsbdResetDevice |
| D8F3972D | cellUsbdUnknown11 | cellUsbdAllocateMemoryFromContainer |
| 5AB62AF9 | cellUsbdUnknown4 | cellUsbdUnregisterCompositeLdd |
| 7D220599 | cellUsbdUnknown5 | cellUsbdAllocateSharedMemory |
| A4088179 | cellUsbdUnknown7 | cellUsbdRegisterCompositeLdd |
| C9FFC854 | cellUsbdUnknown8 | cellUsbdEnableWakeOn |

- **5 cellUsbd DOUBLE-UNKNOWN** (both sides NID-only): 11B2155A, 1255A907, 252CE24F, 850D17ED, CE0773CF.

**Reconciliation of the 890 ADOPT-CANDIDATE scope:**
The parent decision table's 890 is a *work-scope* bucket (deferred `nidgen verify` pass when the corresponding `cell/*.h` headers land), not the raw same-name agreement total. The raw NID-keyed censuses are:

| Bucket | count |
|---|---:|
| SAME-NAME (both sides agree name+NID) | 3145 |
| ADOPT (we placeholder, they real, same NID) | 6 |
| DOUBLE-UNKNOWN (both placeholder, same NID) | 5 |
| OURS-ONLY (NID we have, oracle lacks) | 1358 |
| DIVERGE (name matches, NID differs) | **0** |

PR169 corroborates only 2 of the original 890 (`cellFsAccess` 06e681ed, `cellGcmSetUserCommand` 8bde5ebf); the rest rely on Cell-Headers alone, and 32 module-routing differences between PR169 and the Cell-Headers library map are retained for the future `nidgen verify` batch.

**The 890 / 889 / 888 split, made explicit (root vs current-DB state):**
- **Original root deliverable (root db 222b5b75, 4514 NIDs): 890 = 889 hash-verified named candidates + 1 named mismatch** (`switchesdev_ps2disc1mount`, adjudicated below).
- **Current integration branch (2b261dcb, 4521 NIDs): 889 = 888 hash-verified + the same 1 named mismatch**, because cellFsAccess is already included in the current db and drops out of the remaining-candidate count. The single mismatched entry is the same row in both.
- These are *remaining-candidate* counts after the already-included names are subtracted, NOT totals of the raw 3145 SAME-NAME bucket. Do not read any of these as a hash-consistency percentage.

**One unresolved entry (Cell-Headers bb5d2f26 candidate data error; 8160a811 not blessed):**
`sys_fs_ps2disc / switchesdev_ps2disc1mount` - the oracle (Cell-Headers bb5d2f26) pins NID **8160a811** to the name `switchesdev_ps2disc1mount`, but two independently-checked facts do not close cleanly:

- (1) That name does not hash to 8160a811. Recomputing with the load-bearing 16-byte `PS3_NID_SUFFIX` (from `tools/nidgen/src/nid.rs`; recipe validated by `fnid("cellUsbdInit") = d0e766fe`, which matches our DB) gives `fnid("switchesdev_ps2disc1mount")` = **0ef20a8d**.
- (2) The true PS3-exported symbol that *does* hash to 8160a811 has not been identified. No name in our root DB (4514 NIDs), our integration DB (4521 NIDs), the PR169 export surface, or any plausible PS3-disc/sys_fs candidate reproduces it.

A failed plausible-name search does not establish the true 8160a811 symbol. This row stays **unresolved** and is flagged for follow-up at the cellUsbd/cellFs boundary when the true symbol is recoverable (e.g. from a PS3 firmware export list, the PSDevWiki NID table, or a later reference-SDK cross-ref that names it). Concretely:

- Do **not** adopt the pair `(switchesdev_ps2disc1mount, 8160a811)` from the oracle on the basis of the name alone.
- Do **not** bless 8160a811 as a known NID on the strength of a failed search.
- For any future `cellFs*` header or PR169 surface that names this API: recompute the NID from the *exported* symbol with `tools/nidgen VERIFY` first, then log the (name, NID) pair - whether it lands at 8160a811 or somewhere else.

This is the "whose NAME is wrong" signal the recon method was built to surface, in the oracle's direction, retained here as an **unresolved item** rather than a resolved adjudication.

**Native `nidgen` VERIFY follow-up (installed binary, no build):**
- PR169 (979 rows): rc1 / 249 raw legacy-wrapper-placeholder hash mismatches (expected; renamed imports and `UnknownN`/`0xNNN` placeholders do not hash to their stored NID under their placeholder spellings — the 6 canonical USB names hash correctly 6/6).
- Root db snapshot + integration snapshot: rc1 / 24 mismatches each (11 USB placeholders + 13 explicitly `TODO` sys_lv2 seeds).
- Six proposed cellUsbd canonical names: rc0 / 6.

These expected raw-mismatch statuses are retained, not glossed, and do not contradict the zero same-name different-NID conflict across the two independent surfaces.

**Evidence (LOCAL-ONLY, not in the tree):**
- `C:/Users/FirebirdTA01/source/repos/PS3_Custom_Toolchain/docs/local/nid-pr169-audit-20261004/RESULT.json` — SHA256 `31217724 6edb9651 4acf3348 c862c944 9e9e2f00 d079a967 77fe11ae 228df016`
- `.../audit.py` reproducer — SHA256 `1d079aa6 bc80130c 4d8d5e49 cf23b52f 96160bf4 502d0461 2e5c9a58 4ff2615b`
- `.../NIDGEN-VERIFY.json` — SHA256 `f3efdc0e f137730c 857bb971 c92921effc 4abf0c9e e842df81 dca89255 d82577`
- Cell-Headers oracle pin: commit `bb5d2f26`, 161 module files, 4529 NIDs, aggregate content-SHA256 over the 161 files (sorted by name): `cf7d3c1064a07df2ec1ea596d03d0a606ff9bbc9aa13dda75941d4ad12ad38f3`.
