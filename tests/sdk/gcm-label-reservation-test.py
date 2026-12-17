#!/usr/bin/env python3
"""Every RSX label / local report index our code uses must lie in the declared set of <cell/gcm/ps3tc_gcm_labels.h>.

The ranges come from the header itself (gcm-labels-test --dump, built by gcm-labels-test.sh), never re-typed here.
Scanned, with the owners each tree may use:

  sdk/                         SDK libraries and headers: PSGL- or PROFILER-owned indices only
  samples/profiling/           profiler samples: PROFILER-owned indices only (EXCEPTIONS below, each with a reason)
  APP_SAMPLES                  application samples for the rule: application (unreserved) indices only

Every call of a label or report API is found; its index argument is evaluated from the object-like #defines of its
own tree.  A constant index is checked against the policy.  A non-constant index is accepted only in a FORWARDER
file (an API layer that passes a caller's index through) or when SITES declares the values it can take (each value
is evaluated from the code's own macros and checked).  Anything else fails closed.  Three drift checks pin the code
that hard-codes the rule: libPSGL's label macros, the profiler GCM port's reserved-label test, and the automatic
profiler's default labels and report pool (PS3DK_PROF_AUTO_OPTIONS_INIT), which must be PROFILER-owned.

--self-test proves the scanner refuses: an SDK file using an application label, an unresolvable SDK index, a
profiler sample using a PSGL label, an application sample using a reserved label, a header without the PSGL
ranges and a header without the automatic profiler's report range (the real tree must then fail).
"""
import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SYSTEM, PSGL, PROFILER = 1, 2, 3
OWNER_NAMES = {0: "APPLICATION", SYSTEM: "SYSTEM", PSGL: "PSGL", PROFILER: "PROFILER"}

# name -> (kind, index argument position by argument count)
LABEL_CALLS = {
    "cellGcmGetLabelAddress": {1: 0}, "gcmGetLabelAddress": {1: 0}, "cellGcmIsLabelPassed": {2: 0},
    **{n: {2: 0, 3: 1} for n in (
        "cellGcmSetWriteBackEndLabel", "cellGcmSetWriteTextureLabel", "cellGcmSetWaitLabel",
        "cellGcmSetWriteCommandLabel", "cellGcmSetWriteBackEndLabelUnsafe", "cellGcmSetWriteTextureLabelUnsafe",
        "cellGcmSetWaitLabelUnsafe", "cellGcmSetWriteCommandLabelUnsafe", "rsxSetWriteBackendLabel",
        "rsxSetWriteTextureLabel", "rsxSetWaitLabel", "rsxSetWriteCommandLabel",
        "cellGcmSetWriteBackEndLabelForConditional", "cellGcmSetWriteTextureLabelForConditional",
        "cellGcmSetWriteBackEndLabelForConditionalUnsafe", "cellGcmSetWriteTextureLabelForConditionalUnsafe")},
    # flip with a label wait: (ctx, id, labelIndex, value), or (id, labelIndex, value) without a context
    **{n: {3: 1, 4: 2} for n in ("cellGcmSetFlipWithWaitLabel", "cellGcmSetFlipWithWaitLabelUnsafe")},
}
REPORT_CALLS = {
    "cellGcmSetTimeStamp": {1: 0, 2: 1}, "rsxSetTimeStamp": {2: 1}, "cellGcmGetTimeStamp": {1: 0},
    "gcmGetTimeStamp": {1: 0}, "cellGcmGetTimeStampLocation": {2: 0}, "cellGcmGetReportDataAddress": {1: 0},
    "gcmGetReportDataAddress": {1: 0}, "cellGcmGetReportDataAddressLocation": {2: 0}, "cellGcmGetReport": {2: 1},
    "cellGcmSetReport": {2: 1, 3: 2}, "rsxSetReport": {3: 2},
}
ATTACH = "ps3dk_prof_gpu_attach"  # (ctx, report_first, report_count, label, out)
# The generated Inline / UnsafeInline spellings (<cell/gcm/gcm_command_inline.h>)
# take the same arguments as the checked cellGcm call; cell::Gcm::Inline:: and
# UnsafeInline:: calls already match by their unqualified name.
for _calls in (LABEL_CALLS, REPORT_CALLS):
    for _name in [n for n in _calls if n.startswith("cellGcm")]:
        for _suffix in ("Inline", "UnsafeInline"):
            _calls.setdefault(_name + _suffix, _calls[_name])

FORWARDERS = {
    "sdk/include/cell/gcm.h", "sdk/include/cell/gcm/gcm_cmd_overloads.h", "sdk/include/cell/gcm/gcm_command_c.h",
    "sdk/include/cell/gcm/gcm_command_cpp_explicit.h", "sdk/include/cell/gcm/gcm_command_inline.h",
    "sdk/include/cell/gcm/ps3tc_gcm_labels.h",
    "sdk/libgcm_sys_legacy/src/gcm_legacy_wrappers.c", "sdk/libgcm_cmd/src/gcm_rsx_wrappers.c",
    "sdk/libgcm_cmd/src/gcm_segment.c",  # the segment helper writes the label its caller chose
    "sdk/libgcm_cmd/src/gcm_measure_variable.c",  # the Measure forms count the writer for the caller's label
    "sdk/libps3dkprof/src/rsx/gpu_port_gcm.c",
    "sdk/libedge/src/geom_output.cpp",  # writes the label of the ring that the program gives
    "sdk/libedge/src/ppu_mlaa.cpp",  # writes the label that the program gives to edgePostMlaaInitializeContext
    "samples/gcm/common/gcm_segment_display.h",  # seg_wait_label polls the label its caller passes
}
# (path, call, normalised index expression regex) -> declared value specs: "A" or "A..B", evaluated from the tree
SITES = [
    ("sdk/libPSGL/src/psgl_context.c", "label", r"\(uint8_t\)\(PSGL_LABEL_BUFFER_STATUS\+[\w.>-]+\)",
     ["PSGL_LABEL_BUFFER_STATUS..PSGL_LABEL_BUFFER_STATUS+PSGL_MAX_FRAME_BUFFERS-1"]),
    # pe_fence's port: only ever called with PE_FENCE_LABEL (prof_ext.c, host-tested: "writes only label 242")
    ("samples/profiling/heterogeneous-workload/source/prof_ext_bind.c", "label", r"label", ["PE_FENCE_LABEL"]),
    # the ob_rsx port's bench reports lie below the domain (ob_gpu_run.h static assertion)
    ("samples/profiling/overhead-bench/source/rsx_bind.c", "report", r"i", ["OB_BENCH_REPORT..OB_BENCH_REPORT+1"]),
    ("samples/profiling/overhead-bench/source/rsx_bind.c", "report", r"index",
     ["OB_BENCH_REPORT..OB_GPU_REPORT_FIRST+OB_GPU_REPORT_COUNT-1"]),
    ("samples/profiling/overhead-bench/source/rsx_bind.c", "attach", r"first,count,label",
     ["OB_GPU_REPORT_FIRST,OB_GPU_REPORT_COUNT,OB_GPU_LABEL"]),
    # render_compare's per-buffer status labels: the index is a buffer number kept modulo COLOR_BUFFER_NUM
    ("samples/gcm/common/render_compare.h", "label",
     r"LABEL_BUFFER_STATUS_OFFSET\+(i|g_frame_index|g_buffer_on_display)",
     ["LABEL_BUFFER_STATUS_OFFSET..LABEL_BUFFER_STATUS_OFFSET+COLOR_BUFFER_NUM-1"]),
    # command-segment samples (labels from samples/gcm/common/gcm_segment_labels.h):
    # label_value(index) is called with the retirement, progress and probe labels
    ("samples/gcm/hello-ppu-gcm-call-return/source/main.c", "label", r"index",
     ["SEG_LABEL_RETIRE_0..SEG_LABEL_PROBE"]),
    ("samples/gcm/hello-ppu-gcm-call-return/source/main.c", "label", r"progress_label\[(slot|k)\]",
     ["SEG_LABEL_PROGRESS0..SEG_LABEL_PROGRESS1"]),
    # label(index) reads the nested probe's labels and the warm-up label
    ("samples/gcm/hello-ppu-gcm-nested-call/source/main.c", "label", r"index",
     ["SEG_LABEL_NEST_A..SEG_LABEL_WARM"]),
    ("samples/gcm/hello-spu-gcm-segment/source/main.c", "label", r"progress_label\[(slot|k)\]",
     ["SEG_LABEL_PROGRESS0..SEG_LABEL_PROGRESS1"]),
    # the SPU job carries progress_label[slot] from the PPU (source/main.c)
    ("samples/gcm/hello-spu-gcm-segment/spu/source/main.c", "label", r"\(uint8_t\)j->progress_label",
     ["SEG_LABEL_PROGRESS0..SEG_LABEL_PROGRESS1"]),
]
# profiler-sample indices outside the PROFILER block, each with its reason (never an SDK library)
EXCEPTIONS = {
    ("samples/profiling/ext-probe/source/main.c", "label", 64):
        "E1 probe predates the rule; label 64 is an application label, not SDK-reserved, and the probe links no PSGL",
    ("samples/profiling/rsx-frame/source/main.c", "label", 200):
        "the sample is the application the RSX frame capture observes: its frame fence (LABEL_FENCE, reset and read "
        "back at start) is the application's own label in the application range; the PROFILER block holds AUTO's "
        "own operation and clock labels, which an application fence must never write",
}
# SDK system-label uses: an SDK command whose measured behaviour IS a wait on a SYSTEM label.  Keyed by the
# exact site - (path, enclosing function, called writer, kind, index) - each with its reason; the same label
# anywhere else, including another function or another writer in the same file, still fails.
SDK_SYSTEM_USES = {
    ("sdk/include/cell/gcm.h", "cellGcmSetWaitFlipUnsafe", "cellGcmSetWaitLabelUnsafe", "label", 1):
        "cellGcmSetWaitFlipUnsafe: the flip wait is cellGcmSetWaitLabelUnsafe(ctx, 1, 0) on the system flip label "
        "(measured behaviour of the platform's form)",
}
APP_SAMPLES = ["samples/gcm/hello-ppu-gcm-label-reuse", "samples/gcm/hello-ppu-gcm-main-arena",
               "samples/gcm/hello-ppu-gcm-dxt", "samples/gcm/common",
               "samples/gcm/hello-ppu-gcm-fp-control", "samples/gcm/hello-ppu-gcm-swizzle",
               "samples/gcm/hello-ppu-gcm-call-return", "samples/gcm/hello-ppu-gcm-nested-call",
               "samples/gcm/hello-spu-gcm-segment", "samples/gcm/hello-ppu-cellgcm-state-tour"]

DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)[ \t]+([^\n]*?)[ \t]*(?:/\*.*|//.*)?$", re.M)
CAST = re.compile(r"\(\s*(?:const\s+)?(?:u?int(?:8|16|32|64)_t|u8|u16|u32|u64|s32|unsigned(?:\s+int)?|int)\s*\)")
DECL_ARG = re.compile(r"^\s*(?:const\s+)?(?:u?int(?:8|16|32|64)_t|u8|u16|u32|u64|s32|unsigned|int|CellGcmContextData|"
                      r"gcmContextData|ps3dk_prof_gcm_ctx|uint8_t)\b")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


ENUM_BLOCK = re.compile(r"\benum\b[^{};]*\{([^}]*)\}", re.S)
ENUM_ITEM = re.compile(r"^\s*([A-Za-z_]\w*)\s*=\s*([^,]+?)\s*$")
QUOTED_INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]+"([^"]+)"', re.M)


def macros_of(files):
    """Object-like #defines and enum constants with an explicit value, from Paths or (path, text) pairs."""
    env, clash = {}, set()

    def add(name, value):
        if name in env and env[name] != value:
            clash.add(name)
        env.setdefault(name, value)

    for f in files:
        text = strip_comments(f[1] if isinstance(f, tuple) else f.read_text(errors="replace"))
        for name, value in DEFINE.findall(text):
            add(name, value)
        for block in ENUM_BLOCK.findall(text):
            for item in block.split(","):
                m = ENUM_ITEM.match(item)
                if m:
                    add(m.group(1), m.group(2))
                else:
                    # an implicit member (no "= value"): its value depends on the members
                    # before it, which this scan does not model; the name is ambiguous and
                    # must stay unresolved, never take a value from another declaration
                    bare = re.match(r"^\s*([A-Za-z_]\w*)\s*$", item)
                    if bare:
                        clash.add(bare.group(1))
    for name in clash:
        env.pop(name, None)
    return env


def quoted_includes(files):
    """Headers the given files pull in with #include "..." (one level), outside the given set."""
    have = {f.resolve() for f in files}
    out = []
    for f in files:
        for inc in QUOTED_INCLUDE.findall(f.read_text(errors="replace")):
            p = (f.parent / inc).resolve()
            if p.is_file() and p not in have:
                have.add(p)
                out.append(p)
    return out


def evaluate(expr, env, depth=0):
    """The integer value of a C index expression, or None when it is not a compile-time constant here."""
    s = CAST.sub("", expr)
    for _ in range(12):
        new = re.sub(r"[A-Za-z_]\w*", lambda m: "(" + env[m.group(0)] + ")" if m.group(0) in env else m.group(0), s)
        new = CAST.sub("", new)
        if new == s:
            break
        s = new
    s = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", s)
    if not re.fullmatch(r"[\s0-9a-fA-FxX()+\-*/<>|&~]*", s) or not s.strip():
        return None
    try:
        v = eval(s.replace("/", "//"), {"__builtins__": {}}, {})  # digits and operators only (checked above)
    except Exception:
        return None
    return v if isinstance(v, int) else None


def split_args(text, start):
    """Arguments of the call whose '(' is at text[start]; None if unbalanced."""
    depth, args, cur, i = 0, [], [], start
    while i < len(text):
        c = text[i]
        if c == "(":
            depth += 1
            if depth > 1:
                cur.append(c)
        elif c == ")":
            depth -= 1
            if depth == 0:
                args.append("".join(cur).strip())
                return args
            cur.append(c)
        elif c == "," and depth == 1:
            args.append("".join(cur).strip())
            cur = []
        else:
            cur.append(c)
        i += 1
    return None


# a function definition start: "<type> name(" at the start of a line, the body brace after its parameters
FUNC_START = re.compile(r"^[A-Za-z_][\w \t\*]*?\b(\w+)\s*\([^;{}]*\)\s*\{", re.M)
CALL = re.compile(r"\b(" + "|".join(sorted(set(LABEL_CALLS) | set(REPORT_CALLS) | {ATTACH}, key=len, reverse=True))
                  + r")\s*\(")


def call_sites(path):
    text = strip_comments(path.read_text(errors="replace"))
    for m in CALL.finditer(text):
        args = split_args(text, m.end() - 1)
        if args is None:
            continue
        if args and any(DECL_ARG.match(a) and re.search(r"\w\s*$", a) and " " in a.strip() for a in args):
            continue  # a definition or a prototype, not a call
        line = text.count("\n", 0, m.start()) + 1
        yield m.group(1), args, line, m.start()


def site_values(rel, kind, expr, env):
    norm = re.sub(r"\s+", "", expr)
    for path, k, rx, specs in SITES:
        if path == rel and k == kind and re.fullmatch(rx, norm):
            out = []
            for spec in specs:
                if kind == "attach":
                    first, count, label = (evaluate(x, env) for x in spec.split(","))
                    if None in (first, count, label) or count < 1:
                        return None
                    out.append((first, count, label))
                    continue
                lo, _, hi = spec.partition("..")
                a, b = evaluate(lo, env), evaluate(hi or lo, env)
                if a is None or b is None or a > b:
                    return None
                out.extend(range(a, b + 1))
            return out
    return None


def owner(ranges, kind, index):
    for r in ranges[kind]:
        if r["first"] <= index <= r["last"]:
            return r["owner"]
    return 0


def scan(root, ranges, extra=()):
    """Returns (findings, problems).  extra: (rel path, policy, text) files added for the self-test."""
    limits = ranges["limits"]
    units = []
    for lib in sorted((root / "sdk").iterdir()):
        if lib.is_dir():
            units.append(("sdk", lib, [p for p in lib.rglob("*") if p.suffix in (".c", ".h", ".cc", ".cpp")]))
    for sample in sorted((root / "samples/profiling").iterdir()):
        if sample.is_dir():
            units.append(("profiler", sample, [p for p in sample.rglob("*") if p.suffix in (".c", ".h", ".cc", ".cpp")
                                               and "host-tests" not in p.parts]))
    for rel in APP_SAMPLES:
        d = root / rel
        if not d.is_dir():
            units.append(("missing", d, []))
            continue
        units.append(("app", d, [p for p in d.rglob("*") if p.suffix in (".c", ".h")]))
    for rel, policy, text in extra:
        p = root / ".gcm-label-selftest" / rel
        units.append((policy, p.parent, [(p, text)]))

    allowed = {"sdk": {PSGL, PROFILER}, "profiler": {PROFILER}, "app": {0}}
    findings, problems = [], []
    for policy, unit, files in units:
        if policy == "missing":
            problems.append(f"{unit.relative_to(root)}: application sample for the rule is missing")
            continue
        real = [f for f in files if isinstance(f, Path)]
        # an application sample's names also come from the headers it includes by path (samples/gcm/common)
        env = macros_of(real + (quoted_includes(real) if policy == "app" else [])
                        + [f for f in files if isinstance(f, tuple)])
        for f in files:
            if isinstance(f, tuple):
                path, text = f
                tmp_text = text
            else:
                path, tmp_text = f, None
            rel = str(path.relative_to(root)).replace("\\", "/")
            if rel.endswith("cell/gcm/ps3tc_gcm_labels.h"):
                continue
            if tmp_text is not None:
                fake = root / ".gcm-label-selftest.tmp"
                fake.write_text(tmp_text)
                sites = list(call_sites(fake))
                fake.unlink()
                local_env = dict(env, **dict(DEFINE.findall(strip_comments(tmp_text))))
            else:
                sites = list(call_sites(path))
                local_env = env
            site_text = strip_comments(tmp_text if tmp_text is not None else path.read_text(errors="replace"))
            for name, args, line, offset in sites:
                where = f"{rel}:{line} {name}"
                site = (enclosing_function(site_text, offset), name)
                if name == ATTACH:
                    if len(args) != 5:
                        problems.append(f"{where}: unexpected argument count {len(args)}")
                        continue
                    first, count, label = (evaluate(a, local_env) for a in args[1:4])
                    if None in (first, count, label):
                        declared = site_values(rel, "attach", ",".join(args[1:4]), local_env)
                        if declared is None:
                            if rel in FORWARDERS:
                                continue
                            problems.append(f"{where}: non-constant attach ({', '.join(args[1:4])}) not declared in SITES")
                            continue
                        triples = declared
                    else:
                        triples = [(first, count, label)]
                    for first, count, label in triples:
                        checks = [("label", label)] + [("report", i) for i in range(first, first + count)]
                        for kind, index in checks:
                            findings.append(check(rel, where, policy, kind, index, ranges, limits, allowed, problems))
                    continue
                kind = "label" if name in LABEL_CALLS else "report"
                pos = (LABEL_CALLS if kind == "label" else REPORT_CALLS)[name].get(len(args))
                if pos is None:
                    problems.append(f"{where}: unexpected argument count {len(args)}")
                    continue
                expr = args[pos]
                value = evaluate(expr, local_env)
                if value is None:
                    declared = site_values(rel, kind, expr, local_env)
                    if declared is None:
                        if rel in FORWARDERS:
                            continue
                        problems.append(f"{where}: {kind} index '{expr}' is not a constant and is not declared in SITES")
                        continue
                    values = declared
                else:
                    values = [value]
                for index in values:
                    findings.append(check(rel, where, policy, kind, index, ranges, limits, allowed, problems, site))
    return [f for f in findings if f], problems


def body_end(text, brace):
    """Offset of the brace that closes the body opened at text[brace], skipping string and character
    literals; None when a literal is unterminated or the body never closes (callers then fail closed)."""
    backslash, newline = chr(92), chr(10)
    depth, i = 0, brace
    while i < len(text):
        c = text[i]
        if c in "\"'":
            i += 1
            while i < len(text) and text[i] != c:
                if text[i] == newline:
                    return None
                i += 2 if text[i] == backslash else 1
            if i >= len(text):
                return None
        elif c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return None


def enclosing_function(text, offset):
    """The recognised function whose body (definition start through its matching closing brace) contains
    the call at offset, else None.  Containment is by character offset, so a later function on the same
    physical line is not attributed to it, and braces inside string or character literals do not count; a
    body that cannot be closed attributes nothing (fails closed)."""
    for m in FUNC_START.finditer(text):
        if m.start() > offset:
            break
        end = body_end(text, m.end() - 1)          # m.end() - 1 is the body's opening brace
        if end is None:
            return None
        if offset <= end:
            return m.group(1)
    return None


def check(rel, where, policy, kind, index, ranges, limits, allowed, problems, site=None):
    limit = limits["labels" if kind == "label" else "reports"]
    if not 0 <= index < limit:
        problems.append(f"{where}: {kind} {index} out of range 0..{limit - 1}")
        return None
    o = owner(ranges, kind, index)
    if o in allowed[policy]:
        return (where, kind, index, OWNER_NAMES[o], "ok")
    reason = EXCEPTIONS.get((rel, kind, index)) if policy == "profiler" and o not in (SYSTEM, PSGL) else None
    if not reason and policy == "sdk" and o == SYSTEM:
        logical = rel[len(".gcm-label-selftest/"):] if rel.startswith(".gcm-label-selftest/") else rel
        reason = SDK_SYSTEM_USES.get((logical,) + site + (kind, index)) if site else None
    if reason:
        return (where, kind, index, OWNER_NAMES[o], "exception: " + reason)
    problems.append(f"{where}: {kind} {index} is {OWNER_NAMES[o]}-owned; the {policy} policy allows "
                    + "/".join(OWNER_NAMES[a] for a in sorted(allowed[policy])))
    return None


def drift(root, ranges):
    """Code that hard-codes the rule must agree with the header."""
    problems = []
    psgl_labels = {i for r in ranges["label"] if r["owner"] == PSGL for i in range(r["first"], r["last"] + 1)}
    env = macros_of([root / "sdk/libPSGL/src/psgl_context.c", root / "sdk/libPSGL/src/psgl_context.h"])
    idle, prep, status, frames = (evaluate(n, env) for n in (
        "PSGL_LABEL_INDEX", "PSGL_LABEL_PREPARED_BUFFER", "PSGL_LABEL_BUFFER_STATUS", "PSGL_MAX_FRAME_BUFFERS"))
    if None in (idle, prep, status, frames):
        problems.append("libPSGL: a label macro could not be evaluated")
    else:
        used = {idle, prep} | set(range(status, status + frames))
        if used != psgl_labels:
            problems.append(f"libPSGL uses labels {sorted(used)}, the header reserves {sorted(psgl_labels)} for PSGL")
    port = strip_comments((root / "sdk/libps3dkprof/src/rsx/gpu_port_gcm.c").read_text())
    m = re.search(r"static int gpp_label_reserved\(uint32_t l\)\s*\{\s*return ([^;]+);", port)
    first = evaluate("GPP_LABEL_USER_FIRST", macros_of([root / "sdk/libps3dkprof/src/rsx/gpu_port_gcm.h"]))
    if not m or first is None:
        problems.append("profiler GCM port: gpp_label_reserved or GPP_LABEL_USER_FIRST not found")
    else:
        expr = re.sub(r"(\d+)u", r"\1", m.group(1)).replace("||", " or ").replace("&&", " and ")
        refused = {i for i in range(256) if eval(expr, {"__builtins__": {}}, {"l": i})}
        if refused != psgl_labels:
            problems.append(f"profiler port refuses labels {sorted(refused)}, the header's SDK set is {sorted(psgl_labels)}")
        system_last = max(r["last"] for r in ranges["label"] if r["owner"] == SYSTEM)
        if first != system_last + 1:
            problems.append(f"profiler port's first lendable label {first} is not the first after SYSTEM ({system_last + 1})")
    # The automatic profiler's defaults (size, report_first, report_count, operation_label, clock_label, ...).
    text = strip_comments((root / "sdk/include/ps3dk/prof_auto.h").read_text())
    m = re.search(r"#\s*define\s+PS3DK_PROF_AUTO_OPTIONS_INIT\s*\{([^}]*)\}", text)
    if not m:
        problems.append("prof_auto.h: PS3DK_PROF_AUTO_OPTIONS_INIT not found")
    else:
        vals = [int(v.strip().rstrip("uU")) for v in m.group(1).split(",")]
        first, count, op, clock = vals[1:5]
        for name, label in (("operation", op), ("clock", clock)):
            if owner(ranges, "label", label) != PROFILER:
                problems.append(f"prof_auto.h: default {name} label {label} is not PROFILER-owned")
        bad = [i for i in range(first, first + count) if owner(ranges, "report", i) != PROFILER]
        if bad:
            problems.append(f"prof_auto.h: default report pool {first}..{first + count - 1} includes "
                            f"{len(bad)} non-PROFILER reports (first {bad[0]})")
    return problems


def load_ranges(path):
    out = {"label": [], "report": [], "limits": None}
    for line in Path(path).read_text().splitlines():
        row = json.loads(line)
        if row["kind"] == "limits":
            out["limits"] = row
        else:
            out[row["kind"]].append(row)
    if not out["label"] or not out["limits"]:
        raise SystemExit("FAIL: the range dump is incomplete")
    return out


def run(root, ranges, extra=(), quiet=False):
    findings, problems = scan(root, ranges, extra)
    problems += drift(root, ranges)
    if not quiet:
        for where, kind, index, own, verdict in findings:
            print(f"  {where}: {kind} {index} [{own}] {verdict}")
    return findings, problems


def self_test(root, ranges):
    cases = [
        ("an SDK library using application label 100",
         [("sdk/libfake/src/x.c", "sdk", "void f(void*c){cellGcmSetWriteBackEndLabel(c, 100, 1);}\n")], ranges),
        ("an SDK file other than the flip wait using SYSTEM label 1",
         [("sdk/libfake/src/x.c", "sdk", "void f(void*c){cellGcmSetWaitLabelUnsafe(c, 1, 0);}\n")], ranges),
        ("label 1 in gcm.h outside the flip-wait function (same file, wrong site)",
         [("sdk/include/cell/gcm.h", "sdk",
           "static inline void cellGcmOther(void*c){cellGcmSetWaitLabelUnsafe(c, 1, 0);}\n")], ranges),
        ("label 1 in a split-signature definition after the flip-wait function (wrong site)",
         [("sdk/include/cell/gcm.h", "sdk",
           "static inline void cellGcmSetWaitFlipUnsafe(void*c)\n{\n	cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n"
           "static inline void\nreview_other(void*c)\n{\n	cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n")], ranges,
         "gcm.h:8 "),
        ("label 1 in a function that starts on the flip-wait function's closing-brace line (wrong site)",
         [("sdk/include/cell/gcm.h", "sdk",
           "static inline void cellGcmSetWaitFlipUnsafe(void*c)\n{\n cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}"
           " static inline void review_other(void*c){ cellGcmSetWaitLabelUnsafe(c, 1, 0); }\n")], ranges,
         "gcm.h:4 "),
        ("label 1 after a flip-wait body holding a string literal with a brace (wrong site)",
         [("sdk/include/cell/gcm.h", "sdk",
           'static inline void cellGcmSetWaitFlipUnsafe(void*c)\n{\n (void)"{";\n cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n'
           "static inline void review_other(void*c)\n{\n cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n")], ranges,
         "gcm.h:8 "),
        ("label 1 after a flip-wait body holding a character literal brace (wrong site)",
         [("sdk/include/cell/gcm.h", "sdk",
           "static inline void cellGcmSetWaitFlipUnsafe(void*c)\n{\n (void)'{';\n cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n"
           "static inline void review_other(void*c)\n{\n cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n")], ranges,
         "gcm.h:8 "),
        ("a write to label 1 inside the flip-wait function (wrong writer)",
         [("sdk/include/cell/gcm.h", "sdk",
           "static inline void cellGcmSetWaitFlipUnsafe(void*c){cellGcmSetWriteCommandLabelUnsafe(c, 1, 0);}\n")],
         ranges),
        ("an application sample flipping with a wait on PSGL label 67",
         [("samples/gcm/fake/main.c", "app", "void f(void*c){cellGcmSetFlipWithWaitLabel(c, 0, 67, 0);}\n")], ranges),
        ("an application sample flipping with a wait on PSGL label 67 through the Unsafe form",
         [("samples/gcm/fake/main.c", "app", "void f(void*c){cellGcmSetFlipWithWaitLabelUnsafe(c, 0, 67, 0);}\n")],
         ranges),
        ("an application sample flipping with a wait on PSGL label 67 through the UnsafeInline form",
         [("samples/gcm/fake/main.c", "app",
           "void f(void*c){cellGcmSetFlipWithWaitLabelUnsafeInline(c, 0, 67, 0);}\n")], ranges),
        ("an application sample flipping with a wait on SYSTEM label 1 without a context",
         [("samples/gcm/fake/main.c", "app", "void f(void){cellGcmSetFlipWithWaitLabel(0, 1, 0);}\n")], ranges),
        ("an unresolvable SDK index",
         [("sdk/libfake/src/x.c", "sdk", "void f(void*c,int k){cellGcmSetWaitLabel(c, k + 3, 1);}\n")], ranges),
        ("a profiler sample using PSGL label 65",
         [("samples/profiling/fake/main.c", "profiler", "#define L 65u\nvoid f(void){cellGcmGetLabelAddress(L);}\n")],
         ranges),
        ("a profiler sample lending SYSTEM label 10 to the GPU domain",
         [("samples/profiling/fake/main.c", "profiler", "void f(void*c,unsigned*g){ps3dk_prof_gpu_attach(c,32,2,10,g);}\n")],
         ranges),
        ("an application sample using profiler report 7",
         [("samples/gcm/fake/main.c", "app", "void f(void*c){cellGcmSetTimeStamp(c, 7);}\n")], ranges),
        ("an application sample using PSGL label 65 through an UnsafeInline spelling",
         [("samples/gcm/fake/main.c", "app",
           "void f(void*c){cell::Gcm::UnsafeInline::cellGcmSetWriteBackEndLabel(c, 65, 1);}\n")], ranges),
        ("an application sample using PSGL label 66 through an Inline suffix spelling",
         [("samples/gcm/fake/main.c", "app", "void f(void*c){cellGcmSetWaitLabelInline(c, 66, 1);}\n")], ranges),
        ("an application sample using PSGL label 67 through an enum constant",
         [("samples/gcm/fake/main.c", "app",
           "enum { MY_FIRST = 200, MY_LABEL = 67 };\nvoid f(void*c){cellGcmSetWriteCommandLabel(c, MY_LABEL, 1);}\n")],
         ranges, "label 67 is PSGL-owned"),
        ("an implicit enum member shadowing an explicit one (its value is 67, not the outer 200)",
         [("samples/gcm/fake/main.c", "app",
           "enum { REVIEW_LABEL = 200 };\nvoid f(void*c){ enum { REVIEW_BASE = 66, REVIEW_LABEL };\n"
           "cellGcmSetWriteCommandLabel(c, REVIEW_LABEL, 1);}\n")],
         ranges, "'REVIEW_LABEL' is not a constant"),
        ("two differing explicit enum declarations of one name (ambiguous)",
         [("samples/gcm/fake/main.c", "app",
           "enum { AMB_LABEL = 200 };\nvoid f(void*c){ enum { AMB_LABEL = 67 };\n"
           "cellGcmSetWriteCommandLabel(c, AMB_LABEL, 1);}\n")],
         ranges, "'AMB_LABEL' is not a constant"),
        ("an application sample using PSGL label 65 through the back-end conditional write",
         [("samples/gcm/fake/main.c", "app", "void f(void*c){cellGcmSetWriteBackEndLabelForConditional(c, 65, 1);}\n")],
         ranges),
        ("an application sample using SYSTEM label 10 through the texture conditional write's Unsafe form",
         [("samples/gcm/fake/main.c", "app", "void f(void*c){cellGcmSetWriteTextureLabelForConditionalUnsafe(c, 10, 1);}\n")],
         ranges),
        ("an application sample using PSGL label 66 through the texture conditional write's UnsafeInline form",
         [("samples/gcm/fake/main.c", "app",
           "void f(void*c){cellGcmSetWriteTextureLabelForConditionalUnsafeInline(c, 66, 1);}\n")], ranges),
        ("an application sample using PSGL label 67 through the back-end conditional write's Unsafe form",
         [("samples/gcm/fake/main.c", "app", "void f(void*c){cellGcmSetWriteBackEndLabelForConditionalUnsafe(c, 67, 1);}\n")],
         ranges),
        ("a header without the PSGL ranges", [],
         dict(ranges, label=[r for r in ranges["label"] if r["owner"] != PSGL])),
        ("a header without the automatic profiler's report range", [],
         dict(ranges, report=[r for r in ranges["report"] if r["first"] != 1024])),
    ]
    # cases that must be ACCEPTED: no new problem
    accept = [
        ("a clean explicit application enum label",
         [("samples/gcm/fake/main.c", "app",
           "enum { GOOD_LABEL = 201 };\nvoid f(void*c){cellGcmSetWriteCommandLabel(c, GOOD_LABEL, 1);}\n")]),
        ("application labels through both conditional writes and their Unsafe / Inline forms",
         [("samples/gcm/fake/main.c", "app",
           "void f(void*c){cellGcmSetWriteBackEndLabelForConditional(c, 201, 1);"
           "cellGcmSetWriteTextureLabelForConditional(c, 202, 1);"
           "cellGcmSetWriteBackEndLabelForConditionalUnsafe(c, 203, 1);"
           "cellGcmSetWriteTextureLabelForConditionalInline(c, 204, 1);}\n")]),
    ]
    accept.append(("the flip-wait site itself at the real gcm.h path",
                   [("sdk/include/cell/gcm.h", "sdk",
                     "static inline void cellGcmSetWaitFlipUnsafe(void*c)\n{\n	cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n")]))
    accept.append(("the flip-wait site with brace literals inside its body",
                   [("sdk/include/cell/gcm.h", "sdk",
                     'static inline void cellGcmSetWaitFlipUnsafe(void*c)\n{\n (void)"{"; '
                     "(void)'}';\n cellGcmSetWaitLabelUnsafe(c, 1, 0);\n}\n")]))
    accept.append(("application labels through the flip-with-wait forms (context, Unsafe, Inline, no context)",
                   [("samples/gcm/fake/main.c", "app",
                     "void f(void*c){cellGcmSetFlipWithWaitLabel(c, 0, 201, 1);"
                     "cellGcmSetFlipWithWaitLabelUnsafe(c, 1, 202, 1);"
                     "cellGcmSetFlipWithWaitLabelInline(c, 2, 203, 1);}"
                     "void g(void){cellGcmSetFlipWithWaitLabel(3, 204, 1);}\n")]))
    ok = True
    _, baseline = run(root, ranges, quiet=True)
    for case in cases:
        name, extra, rng = case[:3]
        expect = case[3] if len(case) > 3 else None
        _, problems = run(root, rng, extra, quiet=True)
        # the refusal must be a NEW problem, and an injected case's must name the injected file;
        # where a reason is expected, the new problem must carry it (not just any error)
        new = [p for p in problems if p not in baseline and (not extra or extra[0][0] in p)]
        if expect:
            new = [p for p in new if expect in p]
        good = bool(new)
        ok &= good
        print(f"self-test refuses {name}: {'ok' if good else 'FAIL'}" + (f" ({new[0]})" if new else ""))
    for name, extra in accept:
        _, problems = run(root, ranges, extra, quiet=True)
        new = [p for p in problems if p not in baseline]
        good = not new
        ok &= good
        print(f"self-test accepts {name}: {'ok' if good else 'FAIL'}" + (f" ({new[0]})" if new else ""))
    problems = baseline
    good = not problems
    ok &= good
    print(f"self-test accepts the real tree: {'ok' if good else 'FAIL'}")
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ranges", required=True, help="JSON lines from gcm-labels-test --dump")
    ap.add_argument("--root", type=Path, default=ROOT)
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    ranges = load_ranges(a.ranges)
    if a.self_test:
        ok = self_test(a.root, ranges)
        print("gcm-label-reservation self-test:", "PASS" if ok else "FAIL")
        return 0 if ok else 1
    findings, problems = run(a.root, ranges)
    for p in problems:
        print("FAIL:", p)
    print(f"gcm-label-reservation: {len(findings)} checked indices, {len(problems)} problem(s):",
          "PASS" if not problems else "FAIL")
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
