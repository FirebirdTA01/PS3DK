# hello-ppu-gcm-nested-call

Two variants of one probe.  The ring CALLs an outer segment that itself CALLs
an inner segment; command labels are written before the inner CALL (A), inside
it (I), after it (B) and in the ring after the outer CALL (R).  Every wait is
bounded by a poll count, and the labels that were reached are reported:
NESTED-OK (A I B R), NESTED-STALLED-INNER (A I B), NESTED-STALLED (A only)
or NESTED-OTHER.

- the default SELF runs only the controls: a ring-only label and one level of
  CALL, both of which must complete; a failed control exits 1.
- the `-nested` variant adds the nested CALL itself.

## What it leaves behind on a PS3

On a PS3 the nested variant prints NESTED-STALLED (only label A is reached),
the RSX stays blocked and the PS3 must be restarted.  Run it only on purpose.
On RPCS3 the same variant froze the FIFO.  Progress goes to GCM_SEG_STEP lines
and /dev_hdd0/tmp/gcmseg-crumb.txt.
