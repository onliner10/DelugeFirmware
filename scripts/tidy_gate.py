#!/usr/bin/env python3
"""Strict clang-tidy gate: a few high-signal checks, as errors, on the lines a change touches.

    scripts/tidy_gate.py                       # files changed vs merge-base(HEAD, origin/main)
    scripts/tidy_gate.py --base origin/next    # ... vs another ref
    scripts/tidy_gate.py --whole-files a.cpp   # every finding in the given files, not only changed lines
    scripts/tidy_gate.py --all --whole-files   # whole of src/deluge (slow: a survey, not a gate)

Exit status: 0 clean, 1 findings, 2 setup error. Needs clang-tidy (18+) and the compile database that
`./dbt configure` writes to build/compile_commands.json (configured if missing).

Only findings on changed lines fail by default, so touching an old file doesn't make you fix all of it. The checks
are the ones that have each found real bugs here and have (almost) no false positives; the repo's .clang-tidy is the
broad advisory set the PR review workflow uses.
"""

import argparse
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

CHECKS = [
    "-*",
    "clang-analyzer-core.*",
    "clang-analyzer-cplusplus.NewDelete*",
    "clang-analyzer-cplusplus.Move",
    "clang-analyzer-deadcode.DeadStores",
    "bugprone-use-after-move",
    "bugprone-unused-return-value",
    "bugprone-infinite-loop",
    "bugprone-sizeof-expression",
    "bugprone-sizeof-container",
    "bugprone-integer-division",
    "bugprone-undefined-memory-manipulation",
    "bugprone-misplaced-widening-cast",
    "bugprone-suspicious-memset-usage",
    "bugprone-bool-pointer-implicit-conversion",
    "bugprone-dangling-handle",
    "bugprone-fold-init-type",
    "bugprone-string-literal-with-embedded-nul",
    "bugprone-swapped-arguments",
    "bugprone-terminating-continue",
    "bugprone-redundant-branch-condition",
]

# GCC-only flags that clang rejects (it ignores unknown -W options with -Wno-unknown-warning-option)
DROP_FLAGS = re.compile(
    r"^(-mthumb-interwork|-fdevirtualize-at-ltrans|-fuse-linker-plugin|-fdiagnostics-parseable-fixits|"
    r"-fno-use-cxa-atexit|-fno-threadsafe-statics|-fanalyzer|-flto.*|-ffat-lto-objects|-fno-lto|"
    r"-finline-functions|-fdiagnostics-color=.*|-Wstack-usage=.*|-Werror.*|-W[a-z].*)$"
)
DIAG = re.compile(
    r"^(?P<file>/[^:]+):(?P<line>\d+):(?P<col>\d+): (?P<sev>warning|error): (?P<msg>.*)$"
)

root = Path(__file__).resolve().parent.parent
build = root / "build"
out_dir = build / "tidy-gate"


def git(*args):
    return subprocess.run(
        ["git", "-C", str(root), *args], check=True, capture_output=True, text=True
    ).stdout


def changed_lines(base):
    """{absolute path: set of changed line numbers} for C/C++ files under src/deluge changed since `base`
    (committed or not)."""
    diff = git(
        "diff", "-U0", "--no-color", "--diff-filter=AM", base, "--", "src/deluge"
    )
    result = {}
    path = None
    for line in diff.splitlines():
        if line.startswith("+++ "):
            name = line[4:]
            path = (root / name[2:]).resolve() if name.startswith("b/") else None
            if path is not None and path.suffix not in (".cpp", ".c", ".h", ".hpp"):
                path = None
            if path is not None:
                result.setdefault(path, set())
        elif line.startswith("@@") and path is not None:
            m = re.match(r"@@ -\S+ \+(\d+)(?:,(\d+))? @@", line)
            start, count = int(m.group(1)), int(m.group(2) or 1)
            result[path].update(range(start, start + count))
    return result


def arm_system_includes(compiler):
    proc = subprocess.run(
        [
            compiler,
            "-mcpu=cortex-a9",
            "-mfpu=neon",
            "-mfloat-abi=hard",
            "-E",
            "-x",
            "c++",
            "-",
            "-v",
        ],
        input="",
        capture_output=True,
        text=True,
        check=False,
    )
    lines = proc.stderr.splitlines()
    try:
        first = lines.index("#include <...> search starts here:") + 1
        last = lines.index("End of search list.")
    except ValueError:
        return []
    # GCC's own headers (arm_acle.h, arm_neon.h, stddef.h...) use GCC builtins: clang brings its own versions
    dirs = [
        d.strip()
        for d in lines[first:last]
        if not re.search(r"/lib/gcc/[^/]+/[^/]+/include(-fixed)?$", d.strip())
    ]
    return [arg for d in dirs for arg in ("-isystem", d)]


def load_database():
    database = build / "compile_commands.json"
    if not database.exists():
        print(
            "tidy_gate: no build/compile_commands.json, running ./dbt configure",
            file=sys.stderr,
        )
        subprocess.run([str(root / "dbt"), "configure"], check=True, cwd=root)
    entries = {}
    for entry in json.loads(database.read_text()):
        args = entry.get("arguments") or shlex.split(entry["command"])
        # Each file is listed once per configuration; Debug is enough (and has the debug-only code)
        if not any("CMAKE_INTDIR" in a and "Debug" in a for a in args):
            continue
        entries[Path(entry["file"]).resolve()] = (
            entry["directory"],
            args,
            entry["file"],
        )
    return entries


def clang_args(args, system_includes):
    out = ["clang++" if args[0].endswith("g++") else "clang", "--target=arm-none-eabi"]
    skip = False
    for arg in args[1:]:
        if skip:
            skip = False
            continue
        if arg in ("-o", "-MF", "-MT", "-MQ"):
            skip = True
            continue
        if arg.startswith("--sysroot") or DROP_FLAGS.match(arg):
            continue
        out.append(arg)
    # libstdc++ 14 only offers std::expected when __cpp_concepts >= 202002L, which clang only claims from 19
    # (and, like GCC in C++23, lets a constexpr function read a non-constant)
    # src/arm_neon_shim.h hand-rolls NEON types for clang, which clashes with clang's own arm_neon.h: use only that.
    compat = [
        "-Wno-builtin-macro-redefined",
        "-D__cpp_concepts=202002L",
        "-Wno-invalid-constexpr",
    ]
    compat += ["-DARM_NEON_SHIM_H", "-include", "arm_neon.h"]
    return (
        out
        + system_includes
        + compat
        + ["-nostdlibinc", "-Wno-unknown-warning-option", "-Wno-unknown-attributes"]
    )


def argparser():
    parser = argparse.ArgumentParser(
        prog="tidy",
        description="Strict clang-tidy gate: high-signal checks, as errors, on changed lines (scripts/tidy_gate.py)",
        epilog=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "files", nargs="*", help="Files to check (default: those changed since --base)"
    )
    parser.add_argument(
        "--base",
        help="Git ref to diff against (default: merge-base of HEAD and origin/main)",
    )
    parser.add_argument(
        "--whole-files",
        action="store_true",
        help="Report every finding, not only changed lines",
    )
    parser.add_argument(
        "--all", action="store_true", help="Check every source file under src/deluge"
    )
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count())
    parser.add_argument(
        "--clang-tidy",
        default=shutil.which("clang-tidy-18") or shutil.which("clang-tidy"),
    )
    parser.group = "Development"
    return parser


def main(argv=None):
    args = argparser().parse_args(argv)

    if not args.clang_tidy:
        print(
            "tidy_gate: clang-tidy not found (install clang-tidy-18, or pass --clang-tidy)",
            file=sys.stderr,
        )
        return 2

    entries = load_database()
    if not entries:
        print(
            "tidy_gate: no Debug entries in build/compile_commands.json",
            file=sys.stderr,
        )
        return 2

    # Which lines count: all of them (None), or only those changed since the base
    if args.all:
        targets = {p: None for p in entries if (root / "src/deluge") in p.parents}
    elif args.files:
        base = (
            None
            if args.whole_files
            else (args.base or git("merge-base", "HEAD", "origin/main").strip())
        )
        lines = changed_lines(base) if base else {}
        targets = {}
        for f in args.files:
            path = Path(f).resolve()
            targets[path] = None if args.whole_files else lines.get(path, set())
    else:
        base = args.base or git("merge-base", "HEAD", "origin/main").strip()
        targets = changed_lines(base)
        if args.whole_files:
            targets = {p: None for p in targets}

    # The l10n tables are generated from the .json files, and clang can't evaluate their consteval Language
    # constructor (GCC can): any new UI string would fail the gate there
    for path in [
        p for p in targets if p.parent.name == "l10n" and p.name.startswith("g_")
    ]:
        print(f"tidy_gate: skipping {path.relative_to(root)}: generated")
        del targets[path]

    # Headers aren't in the database: check them through a translation unit that includes them, reporting only
    # diagnostics inside the header itself
    sources, headers = {}, {}
    for path, lines in targets.items():
        (sources if path.suffix in (".cpp", ".c") else headers)[path] = lines
    for header, lines in headers.items():
        including = next(
            (s for s in sources if s.with_suffix("") == header.with_suffix("")), None
        )
        if including is None:
            sibling = header.with_suffix(".cpp")
            including = sibling if sibling.exists() else None
        if including is None:
            print(
                f"tidy_gate: skipping {header.relative_to(root)}: no .cpp next to it to check it through"
            )
            continue
        sources.setdefault(including, set() if lines is not None else None)

    # A source with no entry of its own (e.g. dsp/, built as a unity file) borrows a neighbour's command
    fallback = next(
        e for p, e in entries.items() if "/src/deluge/" in str(p) and p.suffix == ".cpp"
    )
    jobs = []
    for source in sorted(sources):
        if source.suffix not in (".cpp", ".c") or not source.exists():
            continue
        directory, command, file = entries.get(source, fallback)
        command = [str(source) if a == file else a for a in command]
        jobs.append((source, directory, command))
    if not jobs:
        print("tidy_gate: no C/C++ sources under src/deluge to check")
        return 0

    compiler = next(iter(entries.values()))[1][0]
    system_includes = arm_system_includes(compiler)

    # Write a database of clang-compatible commands, so clang-tidy needs no extra flags
    out_dir.mkdir(parents=True, exist_ok=True)
    database = []
    for source, directory, command in jobs:
        database.append(
            {
                "directory": directory,
                "file": str(source),
                "arguments": clang_args(command, system_includes),
            }
        )
    (out_dir / "compile_commands.json").write_text(json.dumps(database, indent=1))

    header_filter = "|".join(re.escape(str(h)) for h in headers) or "^$"
    config = json.dumps(
        {
            "Checks": ",".join(CHECKS),
            "WarningsAsErrors": "*",
            "HeaderFilterRegex": header_filter,
            # `(void)call(); // why` is how this codebase ignores a result on purpose
            "CheckOptions": {"bugprone-unused-return-value.AllowCastToVoid": "true"},
        }
    )

    def run(job):
        source = job[0]
        proc = subprocess.run(
            [
                args.clang_tidy,
                "-p",
                str(out_dir),
                "--quiet",
                f"--config={config}",
                str(source),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        return source, proc.stdout + proc.stderr

    print(f"tidy_gate: checking {len(jobs)} file(s) with {args.clang_tidy}", flush=True)
    findings = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for source, output in pool.map(run, jobs):
            report = []
            keep = False
            for line in output.splitlines():
                m = DIAG.match(line)
                if m:
                    path = Path(m.group("file")).resolve()
                    if path in targets:
                        lines = targets[path]
                        keep = lines is None or int(m.group("line")) in lines
                    else:
                        keep = False  # In a header nobody changed
                    # A compile error means the checks didn't run: always report it
                    if m.group("msg").endswith("[clang-diagnostic-error]"):
                        keep = True
                    if keep:
                        findings += 1
                elif re.match(
                    r"^\d+ (warnings?|errors?) generated", line
                ) or line.startswith("Suppressed "):
                    continue
                if keep:
                    report.append(line)
            if report:
                print("\n".join(report), flush=True)

    if findings:
        print(
            f"\ntidy_gate: {findings} finding(s). Fix them, or if one is a false positive, add "
            "`// NOLINT(<check>): <why>` on that line.",
            file=sys.stderr,
        )
        return 1
    print("tidy_gate: clean")
    return 0


if __name__ == "__main__":
    sys.exit(main())
