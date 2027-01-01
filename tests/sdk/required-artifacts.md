# Required-artifact PR guard

`bash tests/sdk/required-artifacts-test.sh` runs the real
`scripts/gen-required-artifacts.sh --check` on fixture repositories and on a
copy of every repository sample `CMakeLists.txt`. No SDK build is required.
Use `--output <new-directory>` to retain inputs, commands and diagnostics.
From native Windows Python, pass `--bash "C:/Program Files/Git/usr/bin/bash.exe"`;
the runner puts that directory ahead of Windows utilities in its child PATH.

The repository check creates empty archive placeholders from the committed
artifact manifest, including alias paths. Each processor's newlib sysroot supplies its
own `libm.a` placeholder outside the SDK manifest. The checker searches only
the requested processor's tree and also checks PPU portlibs for PPU links.
It matches manifest aliases by path so an alias on one processor cannot hide
a dependency on the other.
The expected install is never generated from the sample scanner's output.
A new literal sample dependency must therefore be promised by the manifest
(or separately justified as a toolchain dependency) before the PR can pass.

This validates declared dependency coverage, not whether release archives
were actually built or contain valid symbols. Packaging still runs the same
check against the real install and validates its other required artifacts.

The generator scans CMake files line by line. The SPU scanner strips text
from `#` to the end of the line so parentheses in comments cannot end a call.
This simple scan treats a quoted `#` as a comment too. The PPU scanner still
treats a closing parenthesis in a comment as the end of the call.

Fixtures exercise quoted and unquoted CMake variables, quoted literal library
names, generated sample-local stubs, no generated stubs, a forced xargs batch
with no stub declaration, missing and uncovered archives, same-named PPU and
SPU archives, alias and portlib collisions, a comment before SPU libraries,
and the zero-PPU/zero-SPU output floors. Negative cases require both the
exact exit status and their expected diagnostic.
