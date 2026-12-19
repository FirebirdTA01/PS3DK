"""List the context-taking cellGcm commands of a preprocessed <cell/gcm.h> (C++)
that have no overload without the context.  Reads stdin; used by
gcm-contextless-overloads-test.sh."""
import re
import sys

# Not commands with a current-context form: they act on the given context, or
# are the Unsafe / Inline / Measure spellings, which have their own rules.
SKIP = re.compile(r"(Unsafe|Inline|Measure|MeasureSize)$")
NOT_COMMANDS = {"cellGcmCallbackForSnc", "cellGcmSetupContextData"}

text = sys.stdin.read()
with_context, without = set(), set()
for m in re.finditer(r"\b(?:void|int32_t|uint32_t|int|uint32_t \*)\s+\*?(cellGcm\w+)\s*\(([^(){};]*)\)\s*[;{]", text):
    name, params = m[1], " ".join(m[2].split())
    if re.match(r"(struct )?CellGcmContextData \*", params):
        with_context.add(name)
    else:
        without.add(name)
commands = {n for n in with_context if not SKIP.search(n)} - NOT_COMMANDS
if len(commands) < 150:
    sys.exit("only %d commands found: the header was not read" % len(commands))
missing = sorted(commands - without)
print("%d commands, %d without a context-free form" % (len(commands), len(missing)))
for name in missing:
    print("  " + name)
sys.exit(1 if missing else 0)
