# Vertex texture fetch readback

Standalone PSL1GHT/RSX measurement with no engine dependency. It probes the
exact shader compiler, SDK libraries and RPCS3 configuration recorded by the
run; it is not a general hardware capability claim. The shaders are compiled
with rsx-cg-compiler; results from different compiler builds are labelled
separately.

`vtf-readback` uploads a 4x4 RGBA32F texture to RSX local memory (64-byte pitch),
binds vertex unit 0 with repeat wrapping and LOD 0, and samples its green lane
through `tex2Dlod`. Sixteen grid vertices each carry a 4x4-pixel marker. Their
distinct, exactly representable heights displace those markers by 1..16 pixels.
The CPU judges every pixel against absolute positions, including background.
It prints the observed height and pixel count of each marker.

Two draws reverse the height order using the same texture allocation. Each
fetch draw must match both the absolute CPU expectation and a no-fetch VP fed
explicit heights. Their images must differ. A zero-height VP must render its
own zero geometry correctly and be rejected by the displaced-height judge.
`-DVTF_FORCE_ZERO=ON` additionally replaces the positive VP: that executable
must exit 1 with `VTF_READBACK_FAIL`, not pass as a normal positive run.

Each draw uses its own vertex allocation; this measures texture updates, not
in-place vertex-buffer updates. A guest CPU self-check pins exact images,
one-pixel mutations and zero geometry before GPU work. Every shader bind starts
from the zero-height VP and validates the intended instruction bounds. A
deliberately skipped bind must render zero geometry and fail the height judge,
so a stale explicit-height VP cannot satisfy the positive checks.

`vtf-rgba8-observe` is a separate process that binds A8R8G8B8 instead. Its
completion marker reports mismatching pixels without inferring support or
requiring rejection. Preserve a refusal, fatal error or timeout as an
observation; never include this row in a claimed positive pass count.

**Do not run `vtf-rgba8-observe` on a console.** On the console it was
tested on (a retail PS3 slim, 2026-12-04), the A8R8G8B8 vertex texture hung
the RSX: the bounded label wait timed out (`VTF_READBACK_FAIL GPU label
timeout`, exit 1), the screen stayed black and the console had to be
rebooted. Other consoles were not tested. It is an RPCS3-only observation
row (`rgba8-manifest.txt`) and stays out of `tests/regression/manifest.txt`.

The PSL1GHT vertex filter command exposes LOD bias, not a selectable min/mag
filter. Off-center coordinates test the expected point result; coordinates
outside [0,1] test repeat. This does not test mipmaps, other wrapping modes,
fragment filtering or simultaneous VP/FP binding.

Measured on a console (retail PS3 slim, 2026-12-04): the RGBA32F probe passes
(`VTF_READBACK_OK failures=0`, exit 0) and the forced-zero build fails as it
must (exit 1). Other texture formats and other consoles are untested.

Build in an isolated copied source/output tree using the installed SDK CMake
modules and explicitly pinned shader compiler. Retain hashes of that compiler,
PPU compiler, libraries, source files, shader containers, ELF/SELF files and
RPCS3. Do not silently substitute a newer shader compiler if the installed one
refuses; retain the refusal and label any newer-compiler result separately.

The host judge test (`PS3TC_REGRESSION_HOST_STUB=ON`) checks exact images,
changed-data/stale images, an extra pixel, no drawing, and bypassed fetch. It
cannot replace GPU evidence. Runtime success requires `VTF_READBACK_OK`, guest
exit 0, zero forbidden/fatal hits, and all controls described above.
