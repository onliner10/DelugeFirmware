"""Run every `./dbt emu check` script in tests/emu/checks/ as a test.

A script picks its card with a `# sd: NAME` line (default "basic"). Dropping a
`.emu` file in that folder turns a quick check into a regression test.
"""

import re
from pathlib import Path

import pytest

CHECKS = sorted((Path(__file__).parent / "checks").glob("*.emu"))


@pytest.mark.parametrize("path", CHECKS, ids=[p.stem for p in CHECKS])
def test_check(path):
    from conftest import _require_built
    from deluge_emu import paths
    from deluge_emu.drive import main as check_main

    _require_built()
    m = re.search(r"^#\s*sd:\s*(\S+)", path.read_text(), re.M)
    sd = m.group(1) if m else "basic"
    rc = check_main([str(path), "--elf", str(paths.default_elf()), "--sd", sd, "-j", "1"])
    assert rc == 0, f"{path.name} failed (rc={rc}); see build-emu/artifacts/"
