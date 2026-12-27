# SPDX-License-Identifier: GPL-3.0-or-later
"""The notebook, run cell after cell."""

import json
from pathlib import Path
from typing import Any

import pytest

NOTEBOOK = Path(__file__).parents[2] / "notebooks" / "contingent_planning.ipynb"


@pytest.mark.engines
def test_the_notebook_shows_what_it_prints(capsys):
    pytest.importorskip("up_pyperplan")
    names: dict[str, Any] = {}
    for cell in json.loads(NOTEBOOK.read_text())["cells"]:
        source = "".join(cell["source"])
        if cell["cell_type"] == "code" and not source.startswith("%pip"):
            exec(source, names)
            shown = "".join(line for output in cell["outputs"] for line in output["text"])
            assert capsys.readouterr().out == shown
