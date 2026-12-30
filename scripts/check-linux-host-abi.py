#!/usr/bin/env python3
"""Refuse Linux packages with a program that Ubuntu 24.04 cannot start.

A program built on a newer system asks for newer symbols (GLIBC_2.43) or
libraries (libpython3.14.so.1.0) and then does not start on an older one.
ldd on the build machine never shows that, so this reads what every x86-64
program and shared library in the given folders needs and compares it with
what Ubuntu 24.04 has.  PS3 files (PPU, SPU) are left out.

usage: check-linux-host-abi.py <folder>...
env:   READELF   the readelf to use (default: readelf)
Exit 0 all start, 1 something is refused, 2 the check itself could not be done.
"""
import os
import re
import struct
import subprocess
import sys

# Library -> the newest version of each kind that Ubuntu 24.04 (noble) defines
# in it, read from its packages.  Not from a developer's machine: a PPA such as
# ubuntu-toolchain-r brings a newer libstdc++ and libgcc_s.
GLIBC = {"GLIBC": "2.39"}
NOBLE = {
    "libc.so.6": {"GLIBC": "2.39", "GLIBC_ABI_DT_RELR": ""},
    "libm.so.6": GLIBC,
    "libdl.so.2": GLIBC,
    "libpthread.so.0": GLIBC,
    "librt.so.1": GLIBC,
    "ld-linux-x86-64.so.2": GLIBC,
    "libgcc_s.so.1": {"GCC": "14.0.0"},
    "libstdc++.so.6": {"GLIBCXX": "3.4.33", "CXXABI": "1.3.15"},
    "libreadline.so.8": {},
    "libhistory.so.8": {},
    "libncursesw.so.6": {"NCURSESW6": "6.2"},
    "libncurses.so.6": {"NCURSES6": "6.2"},
    "libtinfo.so.6": {"NCURSES6_TINFO": "6.4", "NCURSESW6": "6.2"},
    "libexpat.so.1": {},
    "libmpfr.so.6": {},
    "libgmp.so.10": {},
    "libzstd.so.1": {},
    "libxxhash.so.0": {},
    "liblzma.so.5": {"XZ": "5.4"},
    "libz.so.1": {"ZLIB": "1.2.12"},
    "libelf.so.1": {"ELFUTILS": "1.7"},
    "libcrypto.so.3": {"OPENSSL": "3.0.9"},
    "libssl.so.3": {"OPENSSL": "3.0.0"},
    "libasound.so.2": {"ALSA": "1.2.10"},
}
X86_64, PS3_MACHINES = 62, (21, 23)          # PPC64; SPU


def cannot(text):
    print(f"check-linux-host-abi: ERROR {text}", file=sys.stderr)
    sys.exit(2)


def machine_of(path):
    """The ELF machine of a program or shared library; None for other files."""
    try:
        with open(path, "rb") as f:
            head = f.read(64)
    except OSError as e:
        cannot(f"cannot read {path}: {e.strerror}")
    if head[:4] != b"\x7fELF":
        return None
    if len(head) < 20 or head[5] not in (1, 2):
        cannot(f"{path} is a damaged ELF file")
    kind, machine = struct.unpack("<HH" if head[5] == 1 else ">HH", head[16:20])
    return machine if kind in (2, 3) else None


def needs_of(readelf, path):
    """(libraries, [(library, version)]) that a program asks the system for."""
    env = dict(os.environ, LC_ALL="C")
    try:
        r = subprocess.run([readelf, "-dVW", path], capture_output=True, text=True, errors="replace", env=env)
    except OSError as e:
        cannot(f"readelf ({readelf}) cannot be started: {e.strerror}")
    if r.returncode or r.stderr.strip():
        cannot(f"readelf ({readelf}) failed on {path}: {r.stderr.strip()[:300]}")
    if "ynamic section" not in r.stdout:
        cannot(f"readelf ({readelf}) says nothing about the dynamic section of {path}")
    libraries = re.findall(r"\(NEEDED\)\s+Shared library: \[([^\]]+)\]", r.stdout)
    versions, library, inside = [], None, False
    for line in r.stdout.splitlines():
        if line.startswith("Version "):
            inside, library = line.startswith("Version needs section"), None
        elif inside:
            m = re.search(r"\bFile: (\S+)", line)
            if m:
                library = m.group(1)
            m = re.search(r"\bName: (\S+)", line)
            if m:
                versions.append((library, m.group(1)))
    return libraries, versions


def numbers(version):
    return [int(n) for n in re.findall(r"\d+", version)]


def too_new(library, version):
    """Why 24.04 does not have this version, or None when it does."""
    known = NOBLE[library]
    if version in known:                     # a mark without a number
        return None
    kind, _, number = version.rpartition("_")
    if not re.match(r"\d", number) or not known.get(kind):
        return f"{version} of {library} is not in the list of this script"
    limit = known[kind]
    # NCURSESW6_5.3.20021019: the date does not count
    if numbers(number)[: len(numbers(limit))] > numbers(limit):
        return f"{version} of {library}, 24.04 has {kind}_{limit}"
    return None


def main(folders):
    if not folders or any(f.startswith("-") for f in folders):
        cannot("usage: check-linux-host-abi.py <folder>...")
    readelf = os.environ.get("READELF") or "readelf"
    checked = refused = 0
    for folder in folders:
        if not os.path.isdir(folder):
            cannot(f"no such folder: {folder}")
        before = checked
        for base, dirs, files in os.walk(folder, onerror=lambda e: cannot(f"cannot read {e.filename}: {e.strerror}")):
            dirs.sort()
            for name in sorted(files):
                path = os.path.join(base, name)
                if os.path.islink(path):
                    continue
                machine = machine_of(path)
                if machine is None or machine in PS3_MACHINES:
                    continue
                shown = os.path.relpath(path, folder)
                checked += 1
                if machine != X86_64:
                    why = [f"ELF machine {machine} is neither x86-64 nor PS3"]
                else:
                    libraries, versions = needs_of(readelf, path)
                    why = [f"{l} is not in the list of 24.04's libraries" for l in libraries if l not in NOBLE]
                    why += filter(None, (too_new(l, v) for l, v in versions if l in NOBLE))
                if why:
                    refused += 1
                    print(f"REFUSED {shown}: " + "; ".join(why))
        if checked == before:
            cannot(f"no Linux program found in {folder}")
    print(f"check-linux-host-abi: {checked} programs and libraries checked, {refused} refused")
    return 1 if refused else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
