# SPDX-License-Identifier: GPL-3.0-or-later
"""One run: solve one problem once in this process and write the result as JSON.

What is known before solve() is written before it, for the case that the run is killed. Fields of the result:

* `status`, which only the final result has, and in `set_by` whether the "planner" returned it or the "harness" set it.
  The harness sets EXCEPTION here, and TIMEOUT, MEMOUT and CRASH in the driver;
* `plan`: the nodes of a `PlanGraph`, or null;
* `phases`: seconds of wall time per phase;
* `metrics`, `log_messages`: what the planner put into its result;
* `declared_supported`: whether the engine claims to support the kind of the problem;
* `peak_rss_mb`: of this process; the driver replaces it by the peak of the whole process tree if that is larger;
* `output_stream_chars`: how much the planner wrote to the output stream, if it was given one;
* `error`, `traceback`: of an exception.
"""

from __future__ import annotations

import argparse
import json
import resource
import sys
import time
import traceback
from collections.abc import Iterator
from contextlib import contextmanager
from pathlib import Path
from typing import Any

from harness.adapters import ADAPTERS
from harness.manifest import add_source_arguments, load_problem
from harness.plan_graph import PlanGraph


def main() -> None:
    arguments = _parse_arguments()
    result: dict[str, Any] = {"plan": None, "phases": {}, "error": None}
    try:
        with _timed(result["phases"], "total"):
            _solve(arguments, result)
    except BaseException as error:
        result |= {"status": "EXCEPTION", "set_by": "harness", "error": f"{type(error).__name__}: {error}"}
        result["traceback"] = traceback.format_exc()
    result["peak_rss_mb"] = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss / 1024
    arguments.out.write_text(json.dumps(result))


def _parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Solve one problem and write the result as JSON.")
    add_source_arguments(parser)
    parser.add_argument("--out", type=Path, required=True, help="the JSON file to write")
    parser.add_argument("--adapter", choices=ADAPTERS, default="package")
    parser.add_argument("--package-dir", help="directory that contains the up_cpor package to run")
    parser.add_argument("--engine", help="name of the engine, for example MetaCPORPlanning[fast-downward]")
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--param", action="append", default=[], metavar="KEY=VALUE", help="engine parameter")
    parser.add_argument("--timeout", type=float, help="the timeout passed to solve(), in seconds")
    parser.add_argument("--no-support-check", action="store_true", help="solve even if the kind is not supported")
    parser.add_argument("--output-stream", type=Path, help="pass this file to solve() as the output stream")
    parser.add_argument("--memory-gb", type=float, help="limit on the address space that solve() may add, on Linux")
    return parser.parse_args()


def _parameter(text: str) -> tuple[str, Any]:
    """Split KEY=VALUE. The value is read as JSON if it is JSON, otherwise it is a string."""
    key, _, value = text.partition("=")
    try:
        return key, json.loads(value)
    except json.JSONDecodeError:
        return key, value


@contextmanager
def _timed(phases: dict[str, float], name: str) -> Iterator[None]:
    start = time.perf_counter()
    try:
        yield
    finally:
        phases[name] = time.perf_counter() - start


@contextmanager
def _limited_memory(gigabytes: float | None) -> Iterator[None]:
    limits = resource.getrlimit(resource.RLIMIT_AS)
    if gigabytes is not None:
        used = int(Path("/proc/self/statm").read_text().split()[0]) * resource.getpagesize()
        resource.setrlimit(resource.RLIMIT_AS, (used + int(gigabytes * 2**30), limits[1]))
    try:
        yield
    finally:
        resource.setrlimit(resource.RLIMIT_AS, limits)


def _solve(arguments: argparse.Namespace, result: dict[str, Any]) -> None:
    """Fill in `result` step by step, so that an exception leaves what was known before it."""
    phases = result["phases"]
    adapter = ADAPTERS[arguments.adapter](arguments.engine, arguments.package_dir)
    parameters = {"random_seed": arguments.seed} | dict(map(_parameter, arguments.param))
    with _timed(phases, "import_unified_planning"):
        import unified_planning.io  # noqa: F401
        from unified_planning.environment import get_environment
    with _timed(phases, "create_environment"):
        get_environment().credits_stream = None
    with _timed(phases, "import_planner"):
        adapter.load()
    with _timed(phases, "parse"):
        problem = load_problem(arguments)
    with _timed(phases, "engine_setup"):
        planner: Any = adapter.planner(parameters, not arguments.no_support_check)
    supported = bool(planner.supports(problem.kind))
    result["declared_supported"] = supported
    arguments.out.write_text(json.dumps(result))

    options: dict[str, Any] = {}
    if arguments.timeout is not None:
        options["timeout"] = arguments.timeout
    if arguments.output_stream:
        options["output_stream"] = arguments.output_stream.open("w")
    with _limited_memory(arguments.memory_gb), _timed(phases, "solve"):
        answer = planner.solve(problem, **options)
    if arguments.output_stream:
        result["output_stream_chars"] = options["output_stream"].tell()

    result |= {"status": adapter.status(answer, supported), "set_by": "planner"}
    result["metrics"] = answer.metrics
    result["log_messages"] = [message.message for message in answer.log_messages or []]
    if answer.plan is not None:
        result["plan"] = PlanGraph.from_plan(answer.plan).to_json()


if __name__ == "__main__":
    main()
    sys.stdout.flush()
