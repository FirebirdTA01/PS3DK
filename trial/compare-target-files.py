#!/usr/bin/env python3
"""TRIAL BRANCH ONLY.  Compare the PS3 side of two toolchain trees of one commit.

Every file except x86-64 programs and libraries is compared by sha256; an
archive that differs is compared member by member.  Links are compared by target.

usage: compare-target-files.py <tree A> <tree B> <list to write>
Exit 0 equal, 1 different, 2 the comparison could not be done.
"""
import hashlib, os, struct, sys


def die(t):
    print("compare: ERROR", t); sys.exit(2)


def host(data):
    return data[:4] == b"\x7fELF" and data[5] == 1 and struct.unpack("<H", data[18:20])[0] == 62


def tree(root):
    out, skipped = {}, []
    for base, dirs, files in os.walk(root, onerror=lambda e: die(e)):
        for n in dirs + files:
            p = os.path.join(base, n); rel = os.path.relpath(p, root)
            if os.path.islink(p): out[rel] = "link " + os.readlink(p)
            elif n in files:
                data = open(p, "rb").read()
                if host(data) or (data[:8] == b"!<arch>\n" and any(host(m) for _, m in members(data, rel))): skipped.append(rel)
                else: out[rel] = hashlib.sha256(data).hexdigest()
    return out, skipped


def members(data, name):
    """[(name, bytes)] of a GNU archive, in order; the symbol table and the long names included"""
    at, long, out = 8, b"", []
    while at + 60 <= len(data):
        h = data[at:at + 60]
        if h[58:60] != b"`\n": die(f"{name}: damaged archive")
        size = int(h[48:58]); body = data[at + 60:at + 60 + size]; n = h[:16].rstrip()
        if n == b"//": long = body
        elif n[:1] == b"/" and n[1:].isdigit(): n = long[int(n[1:]):].split(b"/\n", 1)[0]
        out.append((n.rstrip(b"/").decode(errors="replace") or "(symbols)", body)); at += 60 + size + (size & 1)
    return out


def where(a, b):
    """what differs in an archive"""
    x, y = members(a, "A"), members(b, "B")
    if [n for n, _ in x] != [n for n, _ in y]: return ["the members or their order differ"]
    return [f"{n}: {len(p)} and {len(q)} bytes" for (n, p), (_, q) in zip(x, y) if p != q] or ["only the headers of members differ"]


def main(a, b, listing):
    for r in (a, b):
        if not os.path.isdir(r): die(f"no folder {r}")
    (x, sx), (y, sy) = tree(a), tree(b)
    archives = sum(n.endswith(".a") for n in x)
    if not x or not y or not archives: die("no target files or no archives found")
    if sorted(sx) != sorted(sy): print("compare: the host programs of the two trees are not the same set:", sorted(set(sx) ^ set(sy))[:20])
    lines = [f"ONLY IN {'A' if n in x else 'B'} {n}" for n in sorted(set(x) ^ set(y))]
    for n in sorted(set(x) & set(y)):
        if x[n] == y[n]: continue
        lines.append(f"DIFFERS {n}")
        if n.endswith(".a"): lines += [f"    {w}" for w in where(open(os.path.join(a, n), "rb").read(), open(os.path.join(b, n), "rb").read())]
    with open(listing, "w") as f: f.write("".join(l + "\n" for l in lines))
    count = sum(not l.startswith("    ") for l in lines)
    print(f"compare: {len(x)} and {len(y)} target files, {archives} archives, {len(sx)} host files left out, {count} different")
    for l in lines[:400]: print(l)
    return 1 if count else 0


if __name__ == "__main__":
    if len(sys.argv) != 4: die("usage: compare-target-files.py <tree A> <tree B> <list>")
    sys.exit(main(*sys.argv[1:]))
