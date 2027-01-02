#!/usr/bin/env python3
"""Exercise an installed SDK's ppu_rules with a small C and C++ program."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

MAKEFILE = """\
include $(PSL1GHT)/ppu_rules
LD := $(if $(filter cpp,$(LANGUAGE)),$(CXX),$(CC))
MODEL := $(if $(filter ilp32,$(ABI)),-mno-psl1ght)
CFLAGS := $(MACHDEP) $(MODEL)
CXXFLAGS := $(CFLAGS)
LDFLAGS := $(MACHDEP) $(MODEL)
LIBPATHS := $(LIBPSL1GHT_LIB)
app.elf: app.o
"""


def check(work, sdk, original):
    def make(*args, rules=sdk, error=None):
        cmd = ["make", "-B", "-s", "app.elf", f"PSL1GHT={rules.as_posix()}", "VERBOSE=1", *args]
        p = subprocess.run(cmd, cwd=work, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if error:
            if p.returncode == 0 or error not in p.stdout:
                raise RuntimeError(f"expected {error} from {cmd}\n{p.stdout}")
        elif p.returncode:
            raise RuntimeError(f"{cmd}\n{p.stdout}")
        return p.stdout

    makefile = work / "Makefile"
    makefile.write_text(MAKEFILE)
    extra = "PS3DK_PPU_LINK_EXTRA=-Wl,--defsym,kept_extra=17"
    on = "PS3_LOADER_HOOK=ON"
    off = "PS3_LOADER_HOOK=OFF"
    nm = shutil.which("powerpc64-ps3-elf-nm")
    for lang in ("c", "cpp"):
        source = work / f"app.{lang}"
        source.write_text("int main(void) { return 0; }\n")
        for abi in ("ilp32", "lp64"):
            args = [f"LANGUAGE={lang}", f"ABI={abi}", extra]
            if abi == "ilp32":
                # The existing ppu_rules convention suppresses the default LP64 library search.
                args.append("PS3DK_PPU_MULTIDIR=")
            for state in (off, on):
                make(*args, state)
                syms = subprocess.check_output([nm, str(work / "app.elf")], text=True)
                if "kept_extra" not in syms:
                    raise RuntimeError("PS3DK_PPU_LINK_EXTRA lost")
                for name in ("__wrap_main", "__wrap_sysProcessExit", "__wrap_sys_process_exit"):
                    if (name in syms) != (state == on):
                        raise RuntimeError(f"{lang} {abi} {state}: wrong symbol {name}")
                print("PASS", lang, abi, state)
        source.unlink()

    (work / "app.c").write_text("int main(void) { return 0; }\n")
    if original:
        # Compare identical install paths, changing only the rules.
        rules = work / "rules"
        rules.mkdir()
        for name in ("base_rules", "data_rules", "ppu_rules"):
            shutil.copyfile(original / name, rules / name)
        # A hidden driver query also expands LD, even though only the recipe
        # is printed by make -n. Count it in the comparison.
        dry = ["-n", extra, "LD=$(info expanding LD)$(CC)"]
        before = make(*dry, rules=rules)
        shutil.copyfile(sdk / "ppu_rules", rules / "ppu_rules")
        if make(*dry, off, rules=rules) != before or make(*dry, rules=rules) != before:
            raise RuntimeError("OFF changed the make commands")
        print("PASS default and OFF match old commands")
    make("-n", on, "PS3DK_PPU_LINK_EXTRA=-lps3dk_run_hook", error="remove the old hook")
    print("PASS duplicate rejected")
    for value in ("1", "on", "ONN"):
        make("-n", f"PS3_LOADER_HOOK={value}", error="PS3_LOADER_HOOK must be ON or OFF")
        print("PASS invalid value rejected:", value)
    make("-n", on, "LD=echo unknown", error="unknown PPU multilib")
    print("PASS unknown ABI rejected")
    empty = work / "empty"
    empty.mkdir()
    for name in ("base_rules", "data_rules", "ppu_rules"):
        shutil.copyfile(sdk / name, empty / name)
    make("-n", on, rules=empty, error="PS3_LOADER_HOOK: missing")
    print("PASS missing archive rejected")
    makefile.write_text("include $(PSL1GHT)/spu_rules\nLD := $(CC)\napp.elf: app.o\n")
    spu = make("-n", off)
    if "spu-gcc" not in spu or "ps3dk_run_hook" in spu or spu != make("-n", on):
        raise RuntimeError("switch affected SPU commands")
    print("PASS SPU commands unchanged")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--original-rules", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp), Path(os.environ["PS3DK"]).resolve(), args.original_rules)
