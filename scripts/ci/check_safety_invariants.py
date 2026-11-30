#!/usr/bin/env python3
"""Static CI guard for DelugeFirmware safety invariants.

Fails if code introduces patterns that repeatedly caused freezes, crashes, or data loss:
  1. Unconditional FREEZE_WITH_ERROR(...) in untrusted input parsers (storage/, sysex.cpp)
     without an ALPHA_OR_BETA_VERSION / ENABLE_SEQUENTIALITY_TESTS guard.
  2. Direct in-place XML overwrite calls createXMLFile(..., true).
"""

import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

UNTRUSTED_PARSER_PATHS = [
    REPO_ROOT / "src/deluge/storage/Deserializer.cpp",
    REPO_ROOT / "src/deluge/storage/JsonDeserializer.cpp",
    REPO_ROOT / "src/deluge/io/midi/sysex.cpp",
]

GUARD_OPEN_RE = re.compile(
    r"^\s*#\s*if.*(ALPHA_OR_BETA_VERSION|ENABLE_SEQUENTIALITY_TESTS)"
)
IF_OPEN_RE = re.compile(r"^\s*#\s*if\b|^\s*#\s*ifdef\b|^\s*#\s*ifndef\b")
IF_CLOSE_RE = re.compile(r"^\s*#\s*endif\b")
FREEZE_RE = re.compile(r"\bFREEZE_WITH_ERROR\s*\(")
CREATE_XML_OVERWRITE_RE = re.compile(r"\bcreateXMLFile\s*\([^;]*,\s*true\b")


def check_unconditional_freeze(path: Path) -> list[str]:
    errors: list[str] = []
    guard_stack: list[bool] = []
    for lineno, line in enumerate(
        path.read_text(encoding="utf-8", errors="replace").splitlines(), 1
    ):
        stripped = line.strip()
        if stripped.startswith("//"):
            continue
        if GUARD_OPEN_RE.match(line):
            guard_stack.append(True)
            continue
        if IF_OPEN_RE.match(line):
            guard_stack.append(False)
            continue
        if IF_CLOSE_RE.match(line):
            if guard_stack:
                guard_stack.pop()
            continue
        if (
            FREEZE_RE.search(line)
            and not any(guard_stack)
            and "ALPHA_OR_BETA_VERSION" not in line
        ):
            rel = path.relative_to(REPO_ROOT)
            errors.append(
                f"{rel}:{lineno}: unconditional FREEZE_WITH_ERROR in untrusted-input parser "
                "(must handle malformed input gracefully without freezing Release firmware)"
            )
    return errors


def check_inplace_xml_overwrite() -> list[str]:
    errors: list[str] = []
    src_dir = REPO_ROOT / "src/deluge"
    for path in sorted(src_dir.rglob("*.cpp")) + sorted(src_dir.rglob("*.h")):
        for lineno, line in enumerate(
            path.read_text(encoding="utf-8", errors="replace").splitlines(), 1
        ):
            if CREATE_XML_OVERWRITE_RE.search(line):
                rel = path.relative_to(REPO_ROOT)
                errors.append(
                    f"{rel}:{lineno}: createXMLFile(..., true) is forbidden; "
                    "use createXMLFileForSafeOverwrite() + finishSafeOverwrite()"
                )
    return errors


def main() -> int:
    errors: list[str] = []
    for path in UNTRUSTED_PARSER_PATHS:
        if path.exists():
            errors.extend(check_unconditional_freeze(path))
    errors.extend(check_inplace_xml_overwrite())

    if errors:
        print("Safety invariant violations found:", file=sys.stderr)
        for err in errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print("Safety invariants OK.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
