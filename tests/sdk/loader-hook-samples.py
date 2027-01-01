#!/usr/bin/env python3
"""Check the declared, built and hooked PPU programs by project and configuration."""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
SOURCE_ONLY = {"profiling/ext-probe", "profiling/overhead-bench", "profiling/spurs-job-zones"}
BOTH = "lv2/hello-lv2-internal-1"
SMOKE = {BOTH, "spu/hello-spu", "sprx/module-export", "lv2/hello-sprx-export",
         "gcm/hello-ppu-gcm-call-return", "sysutil/hello-ppu-font", "spurs/spurs-status",
         "toolchain/hello-ppu-c++17"}


def inventory():
    groups = defaultdict(list)
    for line in Path(__file__).with_suffix(".txt").read_text().splitlines():
        if line and not line.startswith("#"):
            folder, name, options = line.split("|")
            groups[folder, options].append(name)
    return groups


def check_folders(samples, folders):
    actual = {p.parent.relative_to(samples).as_posix() for p in samples.rglob("CMakeLists.txt")
              if p.parent.relative_to(samples).as_posix() != "input/ds3-bench/host-tests"}
    errors = [f"{f}: add it to tests/sdk/loader-hook-samples.txt" for f in sorted(actual - folders)]
    errors.extend(f"{f}: listed in tests/sdk/loader-hook-samples.txt but missing from {samples}"
                  for f in sorted(folders - actual))
    if errors:
        raise SystemExit("\n".join(errors))


def definitions(src, options):
    for item in options.split():
        key, value = item.split("=", 1)
        if value == "@ext":
            value = (Path(os.environ["PS3DK"]).resolve() / "ppu/lib/libps3dkprof_ext.a").as_posix()
        elif value in ("@sha", "@short"):
            file = "main.cpp" if key == "SJ_BUILD_ID" else "main.c"
            digest = hashlib.sha256((src / "source" / file).read_bytes()).hexdigest()
            value = digest if value == "@sha" else digest[:16]
        yield f"-D{key}={value}"


def run(cmd):
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    if result.returncode:
        print(result.stdout, flush=True)
        raise subprocess.CalledProcessError(result.returncode, cmd)
    return result.stdout


def build(src, out, tools, mode, options, expected, both):
    out.mkdir(parents=True, exist_ok=True)
    trace = out / "calls.jsonl"
    cmd = ["cmake", "-G", "Ninja", "-S", src, "-B", out, "-DCMAKE_BUILD_TYPE=Release",
           f"-DCMAKE_TOOLCHAIN_FILE={tools.as_posix()}/cmake/ps3-ppu-toolchain.cmake",
           "--trace-expand", "--trace-format=json-v1", f"--trace-source={src.as_posix()}/CMakeLists.txt",
           f"--trace-redirect={trace}", *definitions(src, options), f"-DPS3_LOADER_HOOK={mode}"]
    if both and mode == "ON":
        legacy = ROOT / "tests/hardware/psgl-sample-boot/run-hook-inject.cmake"
        cmd.append(f"-DCMAKE_PROJECT_INCLUDE={legacy.as_posix()}")
    run(cmd)
    calls = [json.loads(line) for line in trace.read_text(encoding="utf-8").splitlines()]
    targets = [c["args"][0] for c in calls if c.get("cmd") == "ps3_add_self"]
    modules = [c["args"][0] for c in calls if c.get("cmd") == "ps3_add_prx"]
    if sorted(targets) != sorted(expected) or not (targets or modules):
        raise RuntimeError(f"{src}: expected {expected}, declared {targets}, modules {modules}")
    run(["cmake", "--build", out])
    images = {p.name[:-5] for p in out.glob("*.self") if not p.name.endswith(".fake.self")}
    if sorted(images) != sorted(targets):
        raise RuntimeError(f"{src}: declared {targets}, built {sorted(images)}")
    # A hooked PRX can discard the watchdog strings. Keep the raw linked
    # module for an exact comparison before signing or renaming the PRX.
    linked_modules = {name: (out / name).read_bytes() for name in modules}
    for name in targets if mode == "OFF" else []:
        image = (out / name).read_bytes()
        if b"ps3dk-run-watchdog" in image or b"ps3dk-run=" in image:
            raise RuntimeError(f"unexpected hook in {name}")
    checked = []
    if mode == "ON":
        checker = tools / "tools/ps3dk-run/hook-check.py"
        for name in targets:
            output = run([sys.executable, checker, out, name, "--self", out / f"{name}.self"])
            if "HOOK PRESENT" not in output.splitlines():
                raise RuntimeError(f"{name}: no hook verdict in {output}")
            if both:
                objdir = out / "CMakeFiles" / f"{name}.dir"
                main, = objdir.rglob("main.c.obj")
                run(["pwsh", "-NoProfile", "-File", checker.with_suffix(".ps1"),
                     out, name, main.relative_to(objdir)])
            print(f"{name}: HOOK PRESENT", flush=True)
            checked.append(name)
    return checked, linked_modules


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", type=Path, nargs="?")
    ap.add_argument("--suite", choices=["inventory", "smoke", "package", "source"], required=True)
    ap.add_argument("--shard", type=int, default=0)
    ap.add_argument("--shards", type=int, default=1)
    args = ap.parse_args()
    if not 0 <= args.shard < args.shards:
        ap.error("invalid shard")
    groups = inventory()
    folders = {folder for folder, _ in groups}
    if args.suite == "inventory":
        check_folders(ROOT / "samples", folders)
        print(f"Loader inventory covers {len(folders)} PS3 sample folders")
        return
    if args.out is None:
        ap.error("a build directory is required for sample builds")
    sdk = Path(os.environ["PS3DK"]).resolve()
    samples = (sdk if args.suite == "package" else ROOT) / "samples"
    tools = ROOT if args.suite == "smoke" else sdk
    if args.suite == "package":
        folders -= SOURCE_ONLY
        check_folders(samples, folders)
    elif args.suite == "source":
        check_folders(samples, folders)
        folders = SOURCE_ONLY
    else:
        folders = SMOKE
    if not folders.issubset({folder for folder, _ in groups}):
        raise RuntimeError("missing expected project")
    selected = sorted(k for k in groups if k[0] in folders)[args.shard::args.shards]
    start = time.monotonic()
    total = count = 0
    for i, (folder, options) in enumerate(selected):
        expected = [name for name in groups[folder, options] if name != "-"]
        print(folder, options, expected, flush=True)
        off_modules = {}
        for mode in ("OFF", "ON"):
            names, modules = build(samples / folder, args.out.resolve() / str(i), tools, mode,
                                   options, expected, args.suite == "smoke" and folder == BOTH)
            if mode == "OFF":
                off_modules = modules
            else:
                for name in sorted(off_modules.keys() | modules.keys()):
                    if off_modules.get(name) != modules.get(name):
                        raise RuntimeError(f"{folder}: PRX {name} differs between OFF and ON")
                    print(f"{name}: PRX identical with hook OFF and ON", flush=True)
            if mode == "ON" and sorted(names) != sorted(expected):
                raise RuntimeError(f"{folder}: expected {expected}, checked {names}")
            count += len(names)
        total += len(expected)
    print(f"{args.suite}: {len(selected)} configurations, {count}/{total} checked in {time.monotonic()-start:.1f}s")
    if count != total or not total:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
