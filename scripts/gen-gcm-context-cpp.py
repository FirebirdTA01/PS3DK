#!/usr/bin/env python3
"""Generate sdk/include/cell/gcm/gcm_command_cpp_explicit.h.

cell::Gcm::CellGcmContext is the C++ form of a GCM command context: it has
the layout of CellGcmContextData and one member per context-taking command,
named without the cellGcm prefix (context.SetVertexDataArray(...) is
cellGcmSetVertexDataArray(&context, ...)).  The members are generated from
the SDK's own command headers so the class never falls behind them: every
`static inline` function named cellGcm* whose first parameter is a
CellGcmContextData pointer becomes a forwarding member.

It also writes sdk/include/cell/gcm/gcm_command_inline.h: the Inline and
UnsafeInline spellings of every checked context-taking cellGcm* command
(C suffix forms, the cell::Gcm::Inline / UnsafeInline namespaces and their
CellGcmContext classes); see render_inline().  Both generated headers are
excluded from the sources, so a run never reads its own output.

  scripts/gen-gcm-context-cpp.py            write both headers
  scripts/gen-gcm-context-cpp.py --check    exit 1 if either is out of date
  scripts/gen-gcm-context-cpp.py --root DIR  generate for another tree
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
if "--root" in sys.argv[1:]:
    ROOT = pathlib.Path(sys.argv[sys.argv.index("--root") + 1]).resolve()
INC = ROOT / "sdk" / "include"
OUT = INC / "cell" / "gcm" / "gcm_command_cpp_explicit.h"
OUT_INLINE = INC / "cell" / "gcm" / "gcm_command_inline.h"
GENERATED = (OUT, OUT_INLINE)
# gcm_measure.h (scripts/gen-gcm-measure.py) declares the XMeasure / XMeasureSize
# size queries: not commands, so they get no Inline or context-class forms (an
# XMeasure defined elsewhere, such as the flip one in gcm.h, is skipped by name).
MEASURE = INC / "cell" / "gcm" / "gcm_measure.h"
SOURCES = [p for p in sorted((INC / "cell" / "gcm").glob("*.h")) + [INC / "cell" / "gcm.h"]
           if p not in GENERATED and p != MEASURE]

FUNC = re.compile(
    r"static\s+inline\s+(?P<ret>[A-Za-z_][\w\s\*]*?)\s*\b(?P<name>cellGcm\w+)\s*"
    r"\((?P<params>[^()]*(?:\([^()]*\)[^()]*)*)\)\s*\{",
    re.S,
)
CTX = re.compile(r"^\s*(?:struct\s+)?CellGcmContextData\s*\*\s*\w+\s*$")


def split_params(text):
    out, depth, cur = [], 0, ""
    for ch in text:
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def param_name(p):
    p = re.sub(r"\[[^\]]*\]\s*$", "", p).strip()
    m = re.search(r"(\w+)\s*$", p)
    return m.group(1) if m else None


def strip_comments(s):
    s = re.sub(r"/\*.*?\*/", " ", s, flags=re.S)
    return re.sub(r"//[^\n]*", " ", s)


def ppu_only_spans(text):
    """Character spans of `text` that an SPU build does not see: the bodies of
    `#ifndef __SPU__` blocks and of `#if` conditions that require
    !defined(__SPU__) (up to their #else / #endif)."""
    spans, stack, pos = [], [], 0
    for line in text.splitlines(keepends=True):
        d = line.strip()
        if d.startswith("#"):
            word = d[1:].strip().split(None, 1)
            kw = word[0] if word else ""
            arg = word[1] if len(word) > 1 else ""
            if kw in ("if", "ifdef", "ifndef"):
                spu = (kw == "ifndef" and arg.split()[0:1] == ["__SPU__"]) or                       (kw == "if" and "!defined(__SPU__)" in arg.replace(" ", ""))
                stack.append([spu, pos + len(line)])
            elif kw in ("else", "elif") and stack:
                top = stack[-1]
                if top[0]:
                    spans.append((top[1], pos))
                    top[0] = False
            elif kw == "endif" and stack:
                top = stack.pop()
                if top[0]:
                    spans.append((top[1], pos))
        pos += len(line)
    return spans


def collect():
    members, seen = [], set()
    for path in SOURCES:
        text = strip_comments(path.read_text(encoding="utf-8"))
        spans = ppu_only_spans(text)
        for m in FUNC.finditer(text):
            params = split_params(" ".join(m.group("params").split()))
            if not params or not CTX.match(params[0]):
                continue
            if m.group("name").endswith("Measure"):
                continue   # a size query wherever it is defined, never a command
            rest = params[1:]
            if rest == ["void"]:
                rest = []
            names = [param_name(p) for p in rest]
            if any(n is None for n in names):
                continue
            ret = " ".join(m.group("ret").split())
            # one member per signature: the same command can be defined in
            # more than one header (guarded), under other parameter names
            types = tuple(" ".join(p[: p.rfind(n)].split()) + p[p.rfind(n) + len(n):]
                          for p, n in zip(rest, names))
            key = (m.group("name"), types)
            ppu_only = any(a <= m.start() < b for a, b in spans)
            if key in seen:
                # defined again: visible on the SPU if any definition is
                if not ppu_only:
                    for mem in members:
                        if mem[4] == key:
                            mem[5] = False
                continue
            seen.add(key)
            members.append([m.group("name"), ret, rest, names, key, ppu_only])
    members.sort(key=lambda t: (t[0], len(t[2])))
    return members


def render(members):
    lines = [
        "/* cell/gcm/gcm_command_cpp_explicit.h - cell::Gcm::CellGcmContext.",
        " *",
        " * GENERATED by scripts/gen-gcm-context-cpp.py from the SDK's GCM command",
        " * headers; do not edit.  One member per context-taking cellGcm* command,",
        " * named without the prefix: context.SetVertexDataArray(...) is",
        " * cellGcmSetVertexDataArray(&context, ...).  The class adds no data, so a",
        " * CellGcmContextData (gCellGcmCurrentContext, say) can be used as one.",
        " */",
        "#ifndef __PS3DK_CELL_GCM_COMMAND_CPP_EXPLICIT_H__",
        "#define __PS3DK_CELL_GCM_COMMAND_CPP_EXPLICIT_H__",
        "",
        "#ifdef __cplusplus",
        "",
        "namespace cell { namespace Gcm {",
        "",
        "struct CellGcmContext : public CellGcmContextData",
        "{",
    ]
    for name, ret, params, names, _key, ppu_only in members:
        member = name[len("cellGcm"):]
        call = "::%s(this%s)" % (name, "".join(", " + n for n in names))
        body = ("return %s;" % call) if ret != "void" else ("%s;" % call)
        if ppu_only:
            lines.append("#ifndef __SPU__ /* PPU only, as its command */")
        lines.append("    %s %s(%s)" % (ret, member, ", ".join(params)))
        lines.append("    { %s }" % body)
        if ppu_only:
            lines.append("#endif")
    lines += [
        "};",
        "",
        "} }   /* namespace cell::Gcm */",
        "",
        "#endif /* __cplusplus */",
        "",
        "#endif /* __PS3DK_CELL_GCM_COMMAND_CPP_EXPLICIT_H__ */",
        "",
    ]
    return "\n".join(lines)


# A declaration: `[extern] RET cellGcmX(params);` at file scope.  Matches
# start only right after ';', '{' or '}' (a lookbehind, so back-to-back
# declarations are all found: a consuming anchor would eat the ';' that the
# next match needs) once preprocessor lines are blanked (blank_directives).
DECL = re.compile(
    r"(?<=[;{}])\s*(?:extern\s+)?(?P<ret>[A-Za-z_]\w*(?:\s+[A-Za-z_]\w*)*\s*\**)\s*"
    r"\b(?P<name>cellGcm\w+)\s*\((?P<params>[^()]*(?:\([^()]*\)[^()]*)*)\)\s*;",
    re.S,
)


def blank_directives(text):
    """Each preprocessor line becomes ';' and spaces (same length, so
    character offsets, and with them the __SPU__ spans, stay valid)."""
    out = []
    for line in text.splitlines(keepends=True):
        if line.lstrip().startswith("#"):
            body = line.rstrip("\r\n")
            out.append(";" + " " * (len(body) - 1) + line[len(body):] if body else line)
        else:
            out.append(line)
    return "".join(out)


def declarations(text):
    """(name, ret, params, start) of every file-scope cellGcm* declaration in
    comment-stripped `text`."""
    t = ";" + blank_directives(text)   # offsets below are shifted back by this one
    found = []
    for m in DECL.finditer(t):
        ret = " ".join(m.group("ret").split())
        if ret in ("return", "else") or ret.startswith("static"):
            continue
        found.append((m.group("name"), ret, split_params(" ".join(m.group("params").split())),
                      m.start("name") - 1))
    return found


def signature(rest, names):
    # `struct CellGcmX` and `CellGcmX` are one type (the Cell records are
    # typedefs of the same-named tag; gcm_command_link.h uses the tag form
    # where the typedef is not in scope), so the key spells both alike.
    return tuple(re.sub(r"\bstruct\s+(CellGcm\w+)", r"\1", " ".join(p[: p.rfind(n)].split()) + p[p.rfind(n) + len(n):])
                 for p, n in zip(rest, names))


def collect_all():
    """Every context-taking cellGcm* function (inline definitions and plain
    declarations): {(name, types): [ret, rest, names, ppu_only]}."""
    out = {}
    for path in SOURCES:
        text = strip_comments(path.read_text(encoding="utf-8"))
        spans = ppu_only_spans(text)
        items = [(m.group("name"), " ".join(m.group("ret").split()),
                  split_params(" ".join(m.group("params").split())), m.start())
                 for m in FUNC.finditer(text)]
        items += declarations(text)
        for name, ret, params, pos in items:
            if not params or not CTX.match(params[0]):
                continue
            if name.endswith("Measure"):
                continue   # a size query wherever it is defined, never a command
            rest = params[1:]
            if rest == ["void"]:
                rest = []
            names = [param_name(p) for p in rest]
            if any(n is None for n in names):
                continue
            key = (name, signature(rest, names))
            ppu_only = any(a <= pos < b for a, b in spans)
            if key in out:
                if not ppu_only:
                    out[key][3] = False
                continue
            out[key] = [ret, rest, names, ppu_only]
    return out


def classify(funcs):
    """One row per checked command signature (name not ending in Unsafe):
    (name, ret, rest, names, ppu_only, ppu_target, spu_target).  The
    UnsafeInline target on a side is the unchecked twin cellGcm<X>Unsafe with
    the SAME return and parameter types when the twin exists on that side,
    otherwise the checked function itself (the documented fallback)."""
    rows = []
    for (name, types), (ret, rest, names, ppu_only) in sorted(funcs.items()):
        if name.endswith("Unsafe") or name.endswith("Inline"):
            continue
        twin = funcs.get((name + "Unsafe", types))
        twin_ok = twin is not None and twin[0] == ret
        ppu_t = name + "Unsafe" if twin_ok else name
        spu_t = name + "Unsafe" if twin_ok and not twin[3] else name
        rows.append((name, ret, rest, names, ppu_only, ppu_t, spu_t))
    return rows


def render_inline(rows):
    names_count = {}
    for r in rows:
        names_count[r[0]] = names_count.get(r[0], 0) + 1
    L = [
        "/* cell/gcm/gcm_command_inline.h - the Inline and UnsafeInline spellings.",
        " *",
        " * GENERATED by scripts/gen-gcm-context-cpp.py from the SDK's GCM command",
        " * headers; do not edit.  For every checked context-taking cellGcm<X>:",
        " *   cellGcm<X>Inline(ctx, ...)         calls cellGcm<X>(ctx, ...);",
        " *   cellGcm<X>UnsafeInline(ctx, ...)   calls the unchecked twin",
        " *       cellGcm<X>Unsafe(ctx, ...) when one with the same return and",
        " *       parameter types exists (on that side: PPU or SPU), otherwise",
        " *       cellGcm<X>(ctx, ...) itself (\"checked fallback\");",
        " *   cell::Gcm::Inline::cellGcm<X>        the checked functions (using);",
        " *   cell::Gcm::UnsafeInline::cellGcm<X>  the UnsafeInline targets;",
        " *   cell::Gcm::Inline::CellGcmContext / UnsafeInline::CellGcmContext:",
        " *       classes with one member per command (no prefix), as",
        " *       cell::Gcm::CellGcmContext.",
        " * A checked fallback is the checked function, with all of its behaviour",
        " * (its reservation, callback and return value), not an unchecked writer:",
        " * use it with enough room, as any UnsafeInline call.  The fallback map is",
        " * at the end of this file.",
        " */",
        "#ifndef __PS3DK_CELL_GCM_COMMAND_INLINE_H__",
        "#define __PS3DK_CELL_GCM_COMMAND_INLINE_H__",
        "",
    ]

    def guard_open(r, out):
        if r[4]:
            out.append("#ifndef __SPU__ /* PPU only, as its command */")

    def guard_close(r, out):
        if r[4]:
            out.append("#endif")

    def call(target, first, names):
        return "%s(%s%s)" % (target, first, "".join(", " + n for n in names))

    def body(ret, c):
        return ("return %s;" % c) if ret != "void" else ("%s;" % c)

    def unsafe_body(r, first, prefix):
        name, ret, rest, names, ppu_only, ppu_t, spu_t = r
        if ppu_t == spu_t or ppu_only:
            return ["{ %s }" % body(ret, call(prefix + ppu_t, first, names))]
        return ["{",
                "#ifdef __SPU__",
                "    %s" % body(ret, call(prefix + spu_t, first, names)),
                "#else",
                "    %s" % body(ret, call(prefix + ppu_t, first, names)),
                "#endif",
                "}"]

    # C suffix forms (one per name; an overloaded name's other signatures are C++ only)
    seen = set()
    for r in rows:
        name, ret, rest, names = r[0], r[1], r[2], r[3]
        params = ", ".join(["CellGcmContextData *thisContext"] + rest)
        cxx_only = name in seen
        seen.add(name)
        guard_open(r, L)
        if cxx_only:
            L.append("#ifdef __cplusplus /* another signature of an overloaded command */")
        L.append("static inline %s %sInline(%s)" % (ret, name, params))
        L.append("{ %s }" % body(ret, call(name, "thisContext", names)))
        L.append("static inline %s %sUnsafeInline(%s)" % (ret, name, params))
        L += unsafe_body(r, "thisContext", "")
        if cxx_only:
            L.append("#endif")
        guard_close(r, L)

    L += ["", "#ifdef __cplusplus", "", "namespace cell { namespace Gcm {", "", "namespace Inline {"]
    used = set()
    for r in rows:
        if r[0] in used:
            continue
        used.add(r[0])
        guard_open(r, L)
        L.append("    using ::%s;" % r[0])
        guard_close(r, L)
    L += ["", "struct CellGcmContext : public CellGcmContextData", "{"]
    for r in rows:
        name, ret, rest, names = r[0], r[1], r[2], r[3]
        guard_open(r, L)
        L.append("    %s %s(%s)" % (ret, name[len("cellGcm"):], ", ".join(rest)))
        L.append("    { %s }" % body(ret, call("::%sInline" % name, "this", names)))
        guard_close(r, L)
    L += ["};", "", "}   /* namespace Inline */", "", "namespace UnsafeInline {"]
    for r in rows:
        name, ret, rest, names = r[0], r[1], r[2], r[3]
        guard_open(r, L)
        L.append("static inline %s %s(%s)" % (ret, name, ", ".join(["CellGcmContextData *thisContext"] + rest)))
        L.append("{ %s }" % body(ret, call("::%sUnsafeInline" % name, "thisContext", names)))
        guard_close(r, L)
    L += ["", "struct CellGcmContext : public CellGcmContextData", "{"]
    for r in rows:
        name, ret, rest, names = r[0], r[1], r[2], r[3]
        guard_open(r, L)
        L.append("    %s %s(%s)" % (ret, name[len("cellGcm"):], ", ".join(rest)))
        L.append("    { %s }" % body(ret, call("::%sUnsafeInline" % name, "this", names)))
        guard_close(r, L)
    L += ["};", "", "}   /* namespace UnsafeInline */", "", "} }   /* namespace cell::Gcm */", "",
          "#endif /* __cplusplus */", ""]
    # the fallback map
    L.append("/* UnsafeInline targets (PPU | SPU), per checked signature:")
    for r in rows:
        name, ret, rest, names, ppu_only, ppu_t, spu_t = r
        kind = lambda t: "unchecked" if t.endswith("Unsafe") else "CHECKED FALLBACK"
        spu = "-" if ppu_only else kind(spu_t)
        L.append(" *   %s(%s): %s | %s" % (name, ", ".join(rest), kind(ppu_t), spu))
    L += [" */", "", "#endif /* __PS3DK_CELL_GCM_COMMAND_INLINE_H__ */", ""]
    return "\n".join(L)


def main():
    text = render(collect())
    rows = classify(collect_all())
    inline_text = render_inline(rows)
    if "--check" in sys.argv[1:]:
        ok = True
        for path, want in ((OUT, text), (OUT_INLINE, inline_text)):
            current = path.read_text(encoding="utf-8") if path.exists() else ""
            if current != want:
                print("%s is out of date: run scripts/gen-gcm-context-cpp.py" % path.name)
                ok = False
        if not ok:
            return 1
        print("gcm_command_cpp_explicit.h is up to date (%d members)" % text.count("    { "))
        print("gcm_command_inline.h is up to date (%d commands, %d checked fallbacks)" %
              (len(rows), sum(1 for r in rows if not r[5].endswith("Unsafe"))))
        return 0
    OUT_INLINE.write_text(inline_text, encoding="utf-8", newline="\n")
    print("wrote %s (%d commands)" % (OUT_INLINE.relative_to(ROOT), len(rows)))
    if "--check" in sys.argv[1:]:
        current = OUT.read_text(encoding="utf-8") if OUT.exists() else ""
        if current != text:
            print("gcm_command_cpp_explicit.h is out of date: run scripts/gen-gcm-context-cpp.py")
            return 1
        print("gcm_command_cpp_explicit.h is up to date (%d members)" % text.count("    { "))
        return 0
    OUT.write_text(text, encoding="utf-8", newline="\n")
    print("wrote %s (%d members)" % (OUT.relative_to(ROOT), text.count("    { ")))
    return 0


if __name__ == "__main__":
    sys.exit(main())
