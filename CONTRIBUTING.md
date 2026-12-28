<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Contributing

## Rules

**Code**

* Keep it clean and straightforward, and as short as clarity and function allow. Every line has to be read and maintained.
* Solve the general problem, not the instance that came up.
* If a workaround needs a paragraph to justify it, fix the code instead.
* Where the code departs from the papers, a comment that starts with `Deviation:` says what differs. `git grep Deviation:`
  lists them all. Code that implements a step of a paper names it, for example "CPOR Alg. 3".

**Documentation**

* Document functions and classes, briefly.
* Everything is documented in one place, next to its code. Do not repeat it elsewhere, not even in other words; when you
  find copies, merge them.
* [docs/DECISIONS.md](docs/DECISIONS.md) says why: the reasons for a decision, what else was tried and what was measured.
  Whoever changes a decision changes it there, with new measurements.
* Point to another file only if the reader needs it to use or change this code.
* Say what this repository does, not how other packages behave. The exception is a link that explains a workaround for a
  bug of theirs.

**Tests**

* Cover everything with small tests, each for one part of the code, the lowest level first. `tests/core` and
  `tests/python` mirror the code. A line that no test reaches gets a test or is deleted.
* Only `tests/end_to_end` tests everything together. It is there to find what the other tests missed.
* Do not lose coverage. Of two tests that cover the same, keep the faster one.

## Setting up

You need a C++17 compiler, Java 17 or newer for ENHSP, one of the planners that the tests call, and
[uv](https://docs.astral.sh/uv/), which installs everything else in the versions of `uv.lock`:

```bash
uv sync
source .venv/bin/activate
```

## Building and testing

```bash
cmake --workflow --preset test  # configure, build, all tests
cmake --build --preset test     # build only
ctest --preset test             # all tests, without building
pytest                          # the Python tests
pytest --all-problems           # the same on all benchmark problems; add -n auto, it takes 20 minutes on 4 cores
pytest --check-components       # the same, with exact components to compare those of the planner with
build/test/core_tests           # the C++ tests; -tc="*pattern*" selects some
pre-commit run --all-files      # the linters
```

The build puts the extension module and the FF helper into `src/up_cpor`, where the Python tests find them.

## Debugging

* Two more presets are built and tested like `test`, but without the end-to-end tests. `debug` has the address and
  undefined-behaviour sanitizers. To run Python with that build yourself, load them first:
  `LD_PRELOAD="$(gcc -print-file-name=libasan.so) $(gcc -print-file-name=libstdc++.so)" ASAN_OPTIONS=detect_leaks=0`. All
  presets put the module in the same place, so the last build of all targets counts. `coverage` counts what the tests execute; `gcovr` and `coverage report` print it.
* The [README](README.md#finding-out-what-the-planner-does) names the engine parameters that trace the planner.
* If a plan is wrong, run `build/test/core_tests` first. Then solve with `reuse=False`: if that plan is right, a part of
  the plan graph was reused where it is not valid. `validate()` in `benchmarks/harness/validator.py` gives an initial
  state in which the plan fails and the node where it does. Follow that state through the plan, and compare with the
  trace what the planner believed there and which parts it reused.
