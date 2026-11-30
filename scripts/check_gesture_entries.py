#!/usr/bin/env python3
"""Build check: every gesture in gui/combos/gesture_list.h is handled somewhere.

The other half - nothing handled without an entry - is the compiler's job (gui/combos/input_only.h). This catches
an entry whose code was removed: command search would list an action that no longer exists. A gesture counts as
handled when code outside the gesture list and the command search tables names it (`in.is(...)`, `used(...)` ...).

    check_gesture_entries.py <src/deluge> [stamp file to touch on success]
"""

import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
header = (root / "gui/combos/gesture_list.h").read_text(encoding="utf-8")

entries = []
namespace = None
for line in header.splitlines():
    m = re.match(r"namespace (\w+) \{", line)
    if m:
        namespace = m.group(1)
    m = re.match(r"extern (\w*Gesture) const (\w+);", line)
    if m:
        entries.append((namespace, m.group(2)))

skip = {root / "gui/combos/gesture_list.h", root / "gui/combos/gesture_list.cpp"}
code = []
for path in sorted(root.rglob("*")):
    if path.suffix not in (".cpp", ".h") or path in skip:
        continue
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        stripped = line.strip()
        if re.match(r"&[^&]", stripped) or stripped.startswith("//"):
            continue  # A command search table, or a comment
        code.append(line)
code = "\n".join(code)

# Namespace aliases, e.g. `namespace g = deluge::gui::combos::gesture::global;`
aliases = {}
for alias, ns in re.findall(
    r"namespace (\w+) = deluge::gui::combos::gesture::(\w+);", code
):
    aliases.setdefault(ns, set()).add(alias)


def handled(ns, name):
    return any(
        re.search(rf"\b{n}::{name}\b", code) for n in {ns} | aliases.get(ns, set())
    )


dead = [f"{ns}::{name}" for ns, name in entries if not handled(ns, name)]
if dead:
    print(
        "Gestures that no code handles (remove them from gui/combos/gesture_list.h, or name them where the code "
        "handles them):",
        file=sys.stderr,
    )
    for d in dead:
        print(f"  {d}", file=sys.stderr)
    sys.exit(1)

# Every file of the views must read input through the entries: input_only.h, after all its other includes
unguarded = []
for folder in ("gui/views", "gui/ui/keyboard"):
    for path in sorted((root / folder).rglob("*.cpp")):
        includes = re.findall(
            r'^#include "([^"]+)"', path.read_text(encoding="utf-8"), re.MULTILINE
        )
        if not includes or includes[-1] != "gui/combos/input_only.h":
            unguarded.append(str(path.relative_to(root)))
if unguarded:
    print(
        'View files must include "gui/combos/input_only.h" last, so reading a button directly doesn\'t compile:',
        file=sys.stderr,
    )
    for u in unguarded:
        print(f"  {u}", file=sys.stderr)
    sys.exit(1)

print(
    f"{len(entries)} gestures, all handled; view files all take input through the entries"
)
if len(sys.argv) > 2:
    Path(sys.argv[2]).touch()
