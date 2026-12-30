#!/usr/bin/env bash
# Equal texture reads in a fragment program are made once; reads that differ
# in one point stay apart.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/fp_merge_texture_reads_check.py" "${1:?compiler required}"
