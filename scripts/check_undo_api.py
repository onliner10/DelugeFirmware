#!/usr/bin/env python3
"""Build check: the undo history is only reached through ActionScope / ActionRef (model/action/action_ref.h).

    check_undo_api.py <src/deluge> [stamp file to touch on success]

ActionLogger keeps getNewAction(), deleteAllLogs(), updateAction() and its lists private, so most of this is the
compiler's job; this check names the fix, and covers what C++ access can't:

- raw-api: no getNewAction(), deleteAllLogs(), updateAction() or firstAction[] outside model/action/action_logger.*.
  Open an ActionScope for the edit and pass scope.ref() down; wipe the history with actionLogger.resetHistory(why).
- raw-action: no `Action*` (mutable) outside model/action/: take an ActionRef parameter, and to look at the newest
  Action use actionLogger.newestAction() (const). To find one again later, keep its ActionId.
- stored-ref: no ActionRef data member or global (in a header): a ref is only good while its scope is open. Keep an
  ActionId and ActionScope::resume() it.
- low-memory: no invalidateLogs(UndoBarrier::LOW_MEMORY) outside model/action/: out of RAM to record an edit is
  ActionRef::lost(), the one policy.
- escape-hatch: ActionRef::rawForConsequence() is counted per file in RAW_FOR_CONSEQUENCE_ALLOWED, and the count may
  only go down.
"""

import re
import sys
from pathlib import Path

root = Path(sys.argv[1])

LOGGER_FILES = {"model/action/action_logger.cpp", "model/action/action_logger.h"}
ACTION_DIR = "model/action/"

RAW_API = re.compile(
    r"\b(getNewAction|deleteAllLogs|updateAction)\s*\(|\bfirstAction\s*\["
)
RAW_ACTION = re.compile(r"(?<![\w:])(?:::)?Action\s*\*(?!\s*const\b)")
CONST_ACTION = re.compile(r"\bAction\s+const\s*\*|\bconst\s+Action\s*\*")
STORED_REF = re.compile(
    r"^\s*(?:static\s+|inline\s+|extern\s+)*ActionRef\s+\w+\s*(?:=[^;(){}]*)?;",
    re.MULTILINE,
)
LOW_MEMORY = re.compile(r"\binvalidateLogs\s*\(\s*UndoBarrier::LOW_MEMORY\s*\)")
ESCAPE_HATCH = re.compile(r"\brawForConsequence\s*\(")

RAW_FOR_CONSEQUENCE_ALLOWED = {
    # file: number of uses. None at the moment: keep it that way
}


def strip_comments_and_strings(text):
    """Blank out comments and string literals, keeping the line structure."""
    out = []
    i, n = 0, len(text)
    while i < n:
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif text[i] == '"':
            j = i + 1
            while j < n and text[j] != '"' and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append('"' + " " * (j - i - 1) + ('"' if j < n else ""))
            i = j + 1
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


errors = []
escape_hatch_uses = {}

files = sorted(p for p in root.rglob("*") if p.suffix in (".cpp", ".h", ".hpp"))
for path in files:
    rel = path.relative_to(root).as_posix()
    code = strip_comments_and_strings(
        path.read_text(encoding="utf-8", errors="replace")
    )
    in_action_dir = rel.startswith(ACTION_DIR)

    for i, line in enumerate(code.splitlines()):
        where = f"{path}:{i + 1}"
        if rel not in LOGGER_FILES and RAW_API.search(line):
            errors.append(
                f"{where}: getNewAction() / deleteAllLogs() / updateAction() / firstAction[] belong to the ActionLogger. "
                "Open an ActionScope for the edit and pass scope.ref() down; to wipe the history, "
                "actionLogger.resetHistory(UndoBarrier::...)."
            )
        if not in_action_dir and RAW_ACTION.search(CONST_ACTION.sub("", line)):
            errors.append(
                f"{where}: raw Action*: take an ActionRef (model/action/action_ref.h) instead, or for looking at the "
                "newest Action, `Action const*` from actionLogger.newestAction(). Keep an ActionId to find it again."
            )
        if not in_action_dir and LOW_MEMORY.search(line):
            errors.append(
                f"{where}: out of RAM to record an edit is ActionRef::lost() (it invalidates the history), not "
                "invalidateLogs(UndoBarrier::LOW_MEMORY) by hand."
            )
        if (
            ESCAPE_HATCH.search(line)
            and rel != "model/action/action_ref.h"
            and rel not in LOGGER_FILES
        ):
            escape_hatch_uses[rel] = escape_hatch_uses.get(rel, 0) + 1

    if path.suffix in (".h", ".hpp") and not in_action_dir:
        for m in STORED_REF.finditer(code):
            line_no = code.count("\n", 0, m.start()) + 1
            errors.append(
                f"{path}:{line_no}: an ActionRef kept in a member or global outlives the ActionScope it came from. "
                "Keep its ActionId and ActionScope::resume() it."
            )

for rel, count in sorted(escape_hatch_uses.items()):
    if count > RAW_FOR_CONSEQUENCE_ALLOWED.get(rel, 0):
        errors.append(
            f"{root / rel}: {count} uses of ActionRef::rawForConsequence(), "
            f"{RAW_FOR_CONSEQUENCE_ALLOWED.get(rel, 0)} allowed. Use ActionRef's record*() / addNew<>() instead."
        )
for rel, count in sorted(RAW_FOR_CONSEQUENCE_ALLOWED.items()):
    if escape_hatch_uses.get(rel, 0) < count:
        errors.append(
            f"{root / rel}: fewer uses of ActionRef::rawForConsequence() than check_undo_api.py allows "
            f"({escape_hatch_uses.get(rel, 0)} < {count}): lower RAW_FOR_CONSEQUENCE_ALLOWED there."
        )

if errors:
    print(
        "check_undo_api.py: undo history used around ActionScope / ActionRef:",
        file=sys.stderr,
    )
    for e in errors:
        print(e, file=sys.stderr)
    sys.exit(1)

if len(sys.argv) > 2:
    Path(sys.argv[2]).touch()
