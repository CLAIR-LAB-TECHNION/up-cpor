# Development Guide

The engine (`up_cpor/`, `cpp/`) is a native Python/C++ implementation and needs no C#/.NET/Mono to build or run. To work on the code:

## Environment Setup
- **Python**: Use the provided Conda environment `environment.yml`, or a virtual environment with `pip install -r requirements.txt`.
- **C++**: CMake 3.15+ and a C++20 compiler, plus Z3 development headers (`libz3-dev` on Debian/Ubuntu, `z3` via Homebrew on macOS) to build `cpp/`.
- **Testing**: Tests use the `pytest` package (`tests/`, collected by default). The meta-planner tests need the `up-tamer` and `up-pyperplan` Python packages (`up-tamer` requires Python 3.12 or earlier). The C++ test programs are run with `ctest` in `cpp/build`.

## Development Workflow
- **Recompilation is mandatory**: run `./build.sh` after *any* change to the code for the changes to take effect.
