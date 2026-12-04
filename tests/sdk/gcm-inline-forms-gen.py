"""Checks for <cell/gcm/gcm_command_inline.h>, generated from the same rows
gen-gcm-context-cpp.py renders (imported from it, so the test and the header
cannot drift).

usage: gcm-inline-forms-gen.py ROOT OUT_DIR
Writes into OUT_DIR:
  calls_c.inc    C: every C-visible <X>Inline and <X>UnsafeInline (compile check)
  cases.inc      C++: one ROUTE(...) per route and command against its pinned
                 target (the host execution harness, PPU-side targets)
  map.txt        the fallback map: <name>(<types>) ppu=<target> spu=<target>
  totals.txt     rows, routes (= rows * 6), executed, compile_only
Every parameter type must be one this script can synthesise: an
unclassified type fails generation (exit 1), it is never skipped.
cellGcmSetupContextData is classified on its own: its six routes run as
SETUP checks (context fields, stored callback, no words), not as writers.
"""
import importlib.util
import pathlib
import sys

NL = chr(10)
root, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
spec = importlib.util.spec_from_file_location("gen", root / "scripts" / "gen-gcm-context-cpp.py")
gen = importlib.util.module_from_spec(spec)
saved = sys.argv
sys.argv = ["gen", "--root", str(root)]
spec.loader.exec_module(gen)
sys.argv = saved
rows = gen.classify(gen.collect_all())

INTS = {"uint8_t", "uint16_t", "uint32_t", "int32_t", "int16_t", "int8_t", "u8", "u16", "u32",
        "s32", "s16", "s8", "unsigned", "unsigned int", "int", "uint64_t", "u64", "bool", "_Bool",
        "size_t", "CGresource", "CGenum"}
FLOATS = {"float", "f32", "double"}


def arg(ptype, pname):
    t = " ".join(ptype.replace("const ", "").replace("volatile ", "").split())
    low = pname.lower()
    if t in INTS:
        if "offset" in low or low in ("indicies", "indices"):
            return "0x1000"
        if "count" in low or low in ("n", "size", "sizeinwords", "words", "number"):
            return "4"
        if "pitch" in low:
            return "64"
        if low in ("width", "height", "w", "h"):
            return "8"
        return "1"
    if t in FLOATS:
        return "1.5f"
    if t.replace(" ", "") in ("void**", "uint32_t**"):
        return "(%s)&g_outp" % t
    if t.endswith("*") or "[" in ptype:
        return "(%s)(void *)g_blob" % (t if t.endswith("*") else t.split("[")[0].strip() + " *")
    if t in ("CGprogram", "CGparameter"):
        return "(%s)(void *)g_blob" % t
    if t == "CellGcmContextCallback":
        return "g_setup_cb"
    return None


def args_for(rest, names):
    out = []
    for p, n in zip(rest, names):
        ptype = p[: p.rfind(n)] + ("*" if "[" in p[p.rfind(n):] else "")
        a = arg(ptype.strip(), n)
        if a is None:
            return None
        out.append(a)
    return out


SETUP = "cellGcmSetupContextData"
c_lines, case_lines, map_lines, unhandled = [], [], [], []
executed = compile_only = 0
seen_c = set()
for name, ret, rest, names, ppu_only, ppu_t, spu_t in rows:
    map_lines.append("%s(%s) ppu=%s spu=%s" % (name, ", ".join(rest), ppu_t, "-" if ppu_only else spu_t))
    if name == SETUP:
        a = ["g_setbuf", "256u", "g_setup_cb"]
    else:
        a = args_for(rest, names)
    if a is None:
        unhandled.append("%s(%s)" % (name, ", ".join(rest)))
        continue
    tail = "".join(", " + x for x in a)
    guard = ppu_only
    if name not in seen_c:
        seen_c.add(name)
        if guard:
            c_lines.append("#ifndef __SPU__")
        c_lines.append("    (void)%sInline(&ctx%s);" % (name, tail))
        c_lines.append("    (void)%sUnsafeInline(&ctx%s);" % (name, tail))
        if guard:
            c_lines.append("#endif")
    member = name[len("cellGcm"):]
    unchecked = ppu_t.endswith("Unsafe")
    rv = "void" if ret == "void" else ret
    # ROUTE(label, ret, unchecked, target-call-on-CTX, route-call-on-CTX)
    for label, route, target in (
            ("Inline", "%sInline(CTX%s)" % (name, tail), "%s(CTX%s)" % (name, tail)),
            ("UnsafeInline", "%sUnsafeInline(CTX%s)" % (name, tail), "%s(CTX%s)" % (ppu_t, tail)),
            ("ns-Inline", "cell::Gcm::Inline::%s(CTX%s)" % (name, tail), "%s(CTX%s)" % (name, tail)),
            ("ns-UnsafeInline", "cell::Gcm::UnsafeInline::%s(CTX%s)" % (name, tail), "%s(CTX%s)" % (ppu_t, tail)),
            ("class-Inline", "KI.%s(%s)" % (member, ", ".join(a)), "%s(CTX%s)" % (name, tail)),
            ("class-UnsafeInline", "KU.%s(%s)" % (member, ", ".join(a)), "%s(CTX%s)" % (ppu_t, tail))):
        kind = "SETUP" if name == SETUP else (
            "VOID" if rv == "void" else ("PTR" if rv.strip().endswith("*") else "VAL"))
        if guard:
            compile_only += 1
        else:
            executed += 1
        if guard:
            # PPU-only commands wait on the GPU or call firmware: compiled
            # everywhere they exist, never run by the host harness
            case_lines.append("#if !defined(__SPU__) && !defined(GCM_INLINE_FORMS_EXEC)")
        case_lines.append('    ROUTE_%s("%s %s", %s, %d, %s, %s);' % (
            kind, name, label, rv, 1 if (unchecked and "Unsafe" in label) else 0, target, route))
        if guard:
            case_lines.append("#endif")

(out / "calls_c.inc").write_text(NL.join(["/* generated - do not edit */"] + c_lines) + NL, encoding="utf-8", newline=NL)
(out / "cases.inc").write_text(NL.join(["/* generated - do not edit */"] + case_lines) + NL, encoding="utf-8", newline=NL)
(out / "map.txt").write_text(NL.join(map_lines) + NL, encoding="utf-8", newline=NL)
routes = sum(1 for l in case_lines if "ROUTE_" in l)
(out / "totals.txt").write_text("rows %d routes %d executed %d compile_only %d%s" % (
    len(rows), routes, executed, compile_only, NL), encoding="utf-8", newline=NL)
print("rows %d, routes %d = executed %d + compile-only %d (PPU-only commands)" % (
    len(rows), routes, executed, compile_only))
if unhandled:
    print("FAIL: no argument synthesis for: " + "; ".join(unhandled))
    sys.exit(1)
if routes != 6 * len(rows) or executed + compile_only != routes:
    print("FAIL: routes do not reconcile with rows")
    sys.exit(1)
