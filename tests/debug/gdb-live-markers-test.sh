#!/usr/bin/env bash
# The live MARK command file and its checker agree: every required step is
# recognised, an arrived log passes, a log missing a required step fails, and
# the optional (emulator-limited) steps are reported but never fatal.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/gdb_live_markers_selfcheck.py"