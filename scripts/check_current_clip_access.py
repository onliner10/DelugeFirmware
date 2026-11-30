#!/usr/bin/env python3
"""Build check: migrated code reaches the current clip only through the nullable / guaranteed accessors.

    check_current_clip_access.py <src/deluge> [stamp file to touch on success]

The current clip can be null (arranger or song view with no clip open, after the clip is deleted) or another type
than the caller assumes. The old getCurrentClip(), getCurrentInstrumentClip(), getCurrentAudioClip(),
getCurrentOutput(), getCurrentKit(), getCurrentInstrument() and getCurrentOutputType() hand back a raw pointer that
nothing makes the caller check, and Song::getCurrentClip() is the same thing.

Anywhere, `x.orNull()->` is an error: orNull() is for handing the pointer to code that checks it.

In MIGRATED (directories, ending in "/", or single files, relative to src/deluge) none of them may be called. Use:

- currentClip(), currentInstrumentClip(), currentAudioClip(), currentOutput(), currentKit(), currentInstrument()
  (model/song/song.h): a util::Maybe<T>, which has no operator->. Test it (`if (auto clip = currentKit()) ...`), or
  `*` it where it must be there (freezes with an error, rather than read through null).
- currentOutputType(): OutputType::NONE when there's no clip.
- Where a clip must exist (a clip view's own code): the view's clip(), or currentSong->requireInstrumentClip() etc.
- Another song's: song->currentClip() (a Maybe too).

A directory, once listed, stays listed: add to MIGRATED as code moves over, never take away.
"""

import re
import sys
from pathlib import Path

root = Path(sys.argv[1])

MIGRATED = [
    "gui/menu_item/",
    "gui/ui/browser/",
    "gui/ui/sound_editor.cpp",
    "gui/ui/sound_editor.h",
    "gui/views/automation/",
    "gui/views/automation_view.cpp",
    "gui/views/automation_view.h",
    "model/clip/",
    "model/song/",
    "util/maybe.h",
]

# orNull() is for handing the pointer to code that checks it; dereferencing it on the spot is the old bug again
DEREF_OR_NULL = re.compile(r"\.orNull\(\)\s*->")

OLD_API = re.compile(
    r"\bgetCurrent(Clip|InstrumentClip|AudioClip|Output|Kit|Instrument|OutputType)\s*\("
)

# The old API's own declaration and definition (kept for the code not migrated yet)
DEFINES_OLD_API = {"model/song/song.h", "model/song/song.cpp"}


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


def migrated(rel):
    return any(rel == m or (m.endswith("/") and rel.startswith(m)) for m in MIGRATED)


errors = []
for m in MIGRATED:
    if not (root / m).exists():
        errors.append(
            f"{root / m}: listed in MIGRATED in {__file__} but doesn't exist (moved? update the list)"
        )

files = sorted(p for p in root.rglob("*") if p.suffix in (".cpp", ".h", ".hpp", ".c"))
for path in files:
    rel = path.relative_to(root).as_posix()
    code = strip_comments_and_strings(
        path.read_text(encoding="utf-8", errors="replace")
    )
    for lineno, line in enumerate(code.splitlines(), 1):
        # Everywhere, migrated or not: orNull() is new
        if DEREF_OR_NULL.search(line):
            errors.append(
                f"{path}:{lineno}: error: orNull()-> dereferences what may be null. Test the Maybe, or * it where it "
                f"must be there [see scripts/check_current_clip_access.py]"
            )
    if not migrated(rel):
        continue
    for lineno, line in enumerate(code.splitlines(), 1):
        for m in OLD_API.finditer(line):
            if rel in DEFINES_OLD_API and re.match(
                r"\s*(Clip|InstrumentClip|AudioClip|Output|Kit|Instrument|OutputType)\s*\*?\s*(Song::)?getCurrent",
                line,
            ):
                continue
            name = "getCurrent" + m.group(1)
            fix = (
                "currentOutputType() (OutputType::NONE when there's no clip)"
                if m.group(1) == "OutputType"
                else f"current{m.group(1)}() (a Maybe: test it, or * it where it must be there), "
                f"or the view's clip() / currentSong->require{m.group(1)}()"
            )
            errors.append(
                f"{path}:{lineno}: error: {name}() in migrated code: the current clip may be null or another type. "
                f"Use {fix} [see scripts/check_current_clip_access.py]"
            )

if errors:
    print("\n".join(errors), file=sys.stderr)
    sys.exit(1)

if len(sys.argv) > 2:
    Path(sys.argv[2]).touch()
