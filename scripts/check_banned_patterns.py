#!/usr/bin/env python3
"""Build check: code patterns that caused real bugs. Each rule says how to fix a hit.

    check_banned_patterns.py <src/deluge> [stamp file to touch on success]

Rules (silence one hit with a `// lint-allow: <rule> <why>` comment on the line or the line above):

- unreachable: no `__builtin_unreachable()` where the value can come from a file or MIDI (storage/, io/midi/,
  hid/hid_sysex.cpp, or any function that reads with a Deserializer). A corrupt file then means undefined behaviour,
  not a load error.
- deleteAllLogs: no `actionLogger.deleteAllLogs(...)` in a function that holds an Action (from getNewAction() or an
  `Action* action` parameter): it frees that Action under the caller. Use
  `actionLogger.invalidateLogs(UndoBarrier::...)`, which only marks the history stale.
- table-size: a table declared with a named size (`T name[kNum] = {...}`, `std::array<T, kNum> name = {...}`) whose
  initializer lists fewer elements than the size silently zero-fills the rest. The check counts the elements when it
  can work out the size; otherwise the table needs a `static_assert` naming it, or drop the explicit size
  (`T name[] = {...}` / `std::to_array<T>({...})`) and static_assert its size where it matters.
"""

import re
import sys
from pathlib import Path

root = Path(sys.argv[1])

errors = []


def allowed(lines, idx, rule):
    marker = f"lint-allow: {rule}"
    return marker in lines[idx] or (idx > 0 and marker in lines[idx - 1])


def strip_comments_and_strings(text):
    """Blank out comments and string/char literals (keeping line structure) so braces and keywords in them don't
    count."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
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
        elif c == '"' and not re.match(r"R\"", text[i - 1 : i + 1] if i else ""):
            j = i + 1
            while j < n and text[j] != '"' and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append('"' + " " * (j - i - 1) + ('"' if j < n else ""))
            i = j + 1
        elif c == "'" and not (
            i and (text[i - 1].isalnum())
        ):  # not a digit separator (1'000)
            j = i + 1
            while j < n and text[j] != "'" and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            out.append("'" + " " * (j - i - 1) + ("'" if j < n else ""))
            i = j + 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def function_ranges(code_lines):
    """Rough function extents for clang-formatted code: from just after one column-0 `}` to the next."""
    ends = [i for i, line in enumerate(code_lines) if line.startswith("}")]
    ranges = []
    start = 0
    for end in ends:
        ranges.append((start, end))
        start = end + 1
    ranges.append((start, len(code_lines) - 1))
    return ranges


def enclosing(ranges, idx):
    for start, end in ranges:
        if start <= idx <= end:
            return start, end
    return 0, idx


# --- unreachable ------------------------------------------------------------------------------------------------
PARSING_PATHS = ("storage/", "io/midi/", "hid/hid_sysex.cpp")
READS_FILE = re.compile(r"\bDeserializer\b|\breader\.read")

# --- deleteAllLogs ----------------------------------------------------------------------------------------------
HOLDS_ACTION = re.compile(r"getNewAction\s*\(|\bAction\s*\*\s*action\b")


def in_scope(text, pos):
    """Whether the block that `pos` is in is still open at the end of `text` (so a variable declared there is still in
    scope). Text before the function body's `{` (a parameter) counts as open."""
    depth = 0
    for c in text[pos:]:
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
            if depth < 0:
                return False
    return True


# --- lifetime ---------------------------------------------------------------------------------------------------
LIFETIME_TYPES = (
    "Clip|InstrumentClip|AudioClip|Output|Instrument|MelodicInstrument|NonAudioInstrument|MIDIInstrument|"
    "CVInstrument|SoundInstrument|Kit|AudioOutput|Drum|SoundDrum|NonAudioDrum|MIDIDrum|GateDrum|Sound"
)
LIFETIME_DESTRUCTOR_CALL = re.compile(
    rf"(?:->|\.|::)\s*~(?:{LIFETIME_TYPES})\s*\(\s*\)\s*;"
)
LIFETIME_DESTROY_FILE = "model/song/song_lifetime.cpp"
ESCAPE_HATCH = re.compile(r"\bLifetimeKey::escapeHatch\s*\(")
ESCAPE_HATCH_ALLOWED = {
    # file: number of uses. Clips from several makers (gridCloneClip(), gridCreateClipInTrack(), createNewClip())
    # that would all need to return Unattached<Clip>
    "gui/views/session_view.cpp": 2,
}
escape_hatch_uses = {}

# --- table-size -------------------------------------------------------------------------------------------------
TABLE_DECL = re.compile(
    r"(?:std::array\s*<(?P<atype>.+),\s*(?P<asize>[A-Za-z_][\w:]*)\s*>\s*(?P<aname>\w+)\s*=?\s*\{)"
    r"|(?:\b(?P<cname>\w+)\s*\[\s*(?P<csize>[A-Za-z_][\w:]*)\s*\]\s*=\s*\{)"
)
CONST_DEF = re.compile(
    r"(?:constexpr|const)\s+[\w:<>]+(?:\s+[\w:<>]+)*\s+(\w+)\s*=\s*([^;{}]+);"
    r"|^\s*#define\s+(\w+)\s+([^\n]+)$",
    re.MULTILINE,
)


def count_elements(code, open_brace):
    """Number of top-level elements in the brace initializer starting at `open_brace`, or None if it can't tell
    (preprocessor lines inside, unbalanced)."""
    depth = 0
    count = 0
    seen_token = False
    i = open_brace
    while i < len(code):
        c = code[i]
        if c in "{([":
            depth += 1
            if depth == 2:
                seen_token = True
        elif c in "})]":
            depth -= 1
            if depth == 0:
                return count + (1 if seen_token else 0)
        elif depth == 1:
            if c == ",":
                count += 1
                seen_token = False
            elif c == "#" and code[code.rfind("\n", 0, i) + 1 : i].strip() == "":
                return None
            elif not c.isspace():
                seen_token = True
        i += 1
    return None


ENUM_DEF = re.compile(
    r"\benum\b(?:\s+(?:class|struct))?(?:\s+\w+)?(?:\s*:\s*[\w:]+)?\s*\{([^{}]*)\}"
)


def resolve_constants(all_code):
    raw = {}
    for m in CONST_DEF.finditer(all_code):
        name, value = (
            (m.group(1), m.group(2)) if m.group(1) else (m.group(3), m.group(4))
        )
        raw.setdefault(name, set()).add(value.strip())
    for m in ENUM_DEF.finditer(
        all_code
    ):  # Enumerators: implicit values count up from the last explicit one
        previous = "-1"
        for item in m.group(1).split(","):
            item = item.strip()
            if not item:
                continue
            name, _, value = (part.strip() for part in item.partition("="))
            if not re.fullmatch(r"\w+", name):
                break
            value = value or f"({previous}) + 1"
            raw.setdefault(name, set()).add(value)
            previous = value
    resolved = {}

    def value_of(name, depth=0):
        name = name.split("::")[-1]
        if name in resolved:
            return resolved[name]
        values = raw.get(name)
        if not values or len(values) != 1 or depth > 8:
            return None  # Unknown, or defined differently in different places
        expr = next(iter(values))
        expr = re.sub(r"\b(\d+)(?:[uU]?[lL]{0,2}|[lL]{1,2}[uU]?)\b", r"\1", expr)
        expr = re.sub(r"static_cast<\w+>", "", expr)

        def sub(m):
            v = value_of(m.group(0), depth + 1)
            if v is None:
                raise KeyError
            return str(v)

        try:
            expr = re.sub(r"[A-Za-z_][\w:]*", sub, expr)
        except KeyError:
            return None
        if not re.fullmatch(r"[\d\s+\-*/()<>]+", expr):
            return None
        try:
            v = int(eval(expr.replace("/", "//"), {"__builtins__": {}}))
        except (SyntaxError, ZeroDivisionError, TypeError, ValueError):
            return None
        resolved[name] = v
        return v

    return value_of


files = sorted(p for p in root.rglob("*") if p.suffix in (".cpp", ".h", ".hpp", ".c"))
texts = {p: p.read_text(encoding="utf-8", errors="replace") for p in files}
codes = {p: strip_comments_and_strings(t) for p, t in texts.items()}
# Shared constants (kDisplayHeight...) live one level up, in src/definitions*.h
shared = [p for p in sorted(root.parent.glob("*")) if p.suffix in (".h", ".hpp")]
value_of = resolve_constants(
    "\n".join(
        [
            *codes.values(),
            *(
                strip_comments_and_strings(p.read_text(errors="replace"))
                for p in shared
            ),
        ]
    )
)

for path in files:
    rel = path.relative_to(root).as_posix()
    lines = texts[path].splitlines()
    code = codes[path]
    code_lines = code.splitlines()
    ranges = function_ranges(code_lines)

    for i, line in enumerate(code_lines):
        if (
            LIFETIME_DESTRUCTOR_CALL.search(line)
            and rel != LIFETIME_DESTROY_FILE
            and not allowed(lines, i, "lifetime-destructor")
        ):
            errors.append(
                f"{path}:{i + 1}: explicit destructor call on a Clip, Output or Drum. Own it with "
                "lifetime::Unattached<T> (makeUnattached()) until the song has it, or let it go through "
                "Song::retireClip() / retireOutput() / replaceOutput() or Kit::retireDrum()."
            )
        if ESCAPE_HATCH.search(line) and rel != "model/lifetime.h":
            escape_hatch_uses[rel] = escape_hatch_uses.get(rel, 0) + 1

        if "__builtin_unreachable" in line and not allowed(lines, i, "unreachable"):
            start, end = enclosing(ranges, i)
            body = "\n".join(code_lines[start : end + 1])
            if rel.startswith(PARSING_PATHS) or READS_FILE.search(body):
                errors.append(
                    f"{path}:{i + 1}: __builtin_unreachable() in file/MIDI parsing code: a corrupt or unexpected "
                    "value would be undefined behaviour. Handle it (return an error / a default) instead."
                )

        if (
            "deleteAllLogs(" in line
            and rel != "model/action/action_logger.cpp"
            and not re.search(r"\bvoid\s+deleteAllLogs\(", line)
            and not allowed(lines, i, "deleteAllLogs")
        ):
            start, _ = enclosing(ranges, i)
            before = "\n".join(code_lines[start:i])
            if any(in_scope(before, m.start()) for m in HOLDS_ACTION.finditer(before)):
                errors.append(
                    f"{path}:{i + 1}: deleteAllLogs() in a function that holds an Action (getNewAction() or an "
                    "`Action* action` parameter): it frees that Action under the caller. Use "
                    "actionLogger.invalidateLogs(UndoBarrier::...) instead, or add `// lint-allow: deleteAllLogs "
                    "<why it's safe>`."
                )

    for m in TABLE_DECL.finditer(code):
        name = m.group("aname") or m.group("cname")
        size = m.group("asize") or m.group("csize")
        open_brace = m.end() - 1
        # std::array<T, N> x = {{...}}: the elements are in the inner braces
        inner = re.match(r"\{\s*\{", code[open_brace:])
        count = count_elements(code, open_brace)
        if m.group("aname") and inner and count == 1:
            count = count_elements(code, open_brace + inner.end() - 1)
        if re.match(r"[a-jl-z]|k[^A-Z]", size):
            continue  # Sized by a variable or template parameter (`n`), not a named table size
        if count is None or count <= 1:
            continue  # `= {}`, `= {0}`, `{nullptr}`: deliberately filled
        line_no = code.count("\n", 0, m.start())
        if allowed(lines, line_no, "table-size"):
            continue
        expected = value_of(size)
        where = f"{path}:{line_no + 1}"
        if expected is not None:
            if count != expected:
                errors.append(
                    f"{where}: `{name}` is declared with {size} = {expected} elements but its initializer lists "
                    f"{count}; the rest would silently be zero. Fix the table (or the size)."
                )
            continue
        if re.search(rf"static_assert\s*\([^;]*\b{re.escape(name)}\b", code):
            continue
        errors.append(
            f"{where}: `{name}` is sized by `{size}`, which this check can't evaluate, and has a {count}-element "
            f"initializer: a missing entry would silently be zero. Add `static_assert(...)` naming `{name}` that "
            f"pins its element count, or drop the explicit size (`T {name}[] = {{...}}` / std::to_array), or "
            f"`// lint-allow: table-size <why>`."
        )

for rel, count in sorted(escape_hatch_uses.items()):
    if count > ESCAPE_HATCH_ALLOWED.get(rel, 0):
        errors.append(
            f"{root / rel}: {count} uses of LifetimeKey::escapeHatch(), {ESCAPE_HATCH_ALLOWED.get(rel, 0)} allowed. "
            "Own the object with lifetime::Unattached<T> instead (see model/lifetime.h)."
        )
for rel, count in sorted(ESCAPE_HATCH_ALLOWED.items()):
    if escape_hatch_uses.get(rel, 0) < count:
        errors.append(
            f"{root / rel}: fewer uses of LifetimeKey::escapeHatch() than check_banned_patterns.py allows "
            f"({escape_hatch_uses.get(rel, 0)} < {count}): lower ESCAPE_HATCH_ALLOWED there."
        )

if errors:
    print("check_banned_patterns.py: banned patterns found:", file=sys.stderr)
    for e in errors:
        print(e, file=sys.stderr)
    sys.exit(1)

if len(sys.argv) > 2:
    Path(sys.argv[2]).touch()
