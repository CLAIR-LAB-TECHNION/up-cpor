# SPDX-License-Identifier: GPL-3.0-or-later
"""FfProcessPlanner and its helper program: every way in which a call can end. FF's answers are checked in C++."""

import ctypes
import fcntl
import json
import os
import resource
import select
import signal
import socket
import struct
import subprocess
import sys
import time
from collections.abc import Iterator
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, suppress
from pathlib import Path

import pytest

from up_cpor import _core
from up_cpor._core import ClassicalResult, ClassicalTask, FfProcessPlanner

Outcome = ClassicalResult.Outcome
HELPER = Path(_core.__file__).with_name("up-cpor-ff")
SANITIZED = "libasan" in os.environ.get("LD_PRELOAD", "")
LIMITS_MEMORY = pytest.mark.skipif(
    sys.platform == "darwin" or SANITIZED,
    reason="macOS does not limit the address space, and the address sanitizer needs more than the limit",
)
LIMITS_DESCRIPTORS = pytest.mark.skipif(SANITIZED, reason="the sanitizers open pipes for their own checks")


def task(facts: int, initial: list[int], goal: list[int], operators) -> ClassicalTask:
    """Operators are given as the facts that they need, add and delete, and a condition of the effect if it has one."""
    return ClassicalTask(
        facts,
        initial,
        goal,
        [
            ClassicalTask.Operator(pre, [ClassicalTask.Effect(*condition or [[]], add, delete)])
            for pre, add, delete, *condition in operators
        ],
    )


ONE_STEP = (2, [0], [1], [([1], [0], []), ([0], [1], [0])])


def endless(facts: int = 82):
    """A goal of two facts that exclude each other, and 40 switches: a complete search looks at 3 * 2**40 states."""
    a, b = 80, 81
    operators: list[tuple[list[int], ...]] = [([], [a], [b]), ([], [b], [a])]
    for on in range(0, 80, 2):
        operators += [([on], [on + 1], [on]), ([on + 1], [on], [on + 1])]
    return facts, list(range(0, 80, 2)), [a, b], operators


def solve(problem, helper=HELPER, seconds=None):
    run = _core.Run()
    run.deadline.start(seconds)
    return FfProcessPlanner(str(helper)).solve(task(*problem), run.deadline)


@pytest.fixture
def script(tmp_path):
    """Makes a helper out of the lines of a shell script. Descriptor 0 is the connection to the caller."""

    def make(lines: str, name: str = "helper") -> Path:
        path = tmp_path / name
        path.write_text(f"#!/bin/sh\n{lines}\n")
        path.chmod(0o755)
        return path

    return make


# ------------------------------------------------------------------------------------------------------ the planner


def test_a_plan():
    result = solve(ONE_STEP)
    assert (result.outcome, result.plan) == (Outcome.PLAN, [1])


ANSWER = r"printf '\0\0\0\0\1\0\0\0\1\0\0\0' >&0"  # the plan of ONE_STEP


@pytest.mark.parametrize(
    "lines, outcome, reason",
    [
        (r"printf '\2\0\0\0\0\0\0\0' >&0", Outcome.CUT_OFF, "more effects"),
        ("kill -KILL $$", Outcome.OUT_OF_MEMORY, "was killed"),
        ("kill -TERM $$", Outcome.INTERNAL_ERROR, "signal 15"),
        ("exit 12", Outcome.INTERNAL_ERROR, "status 12"),
        (f"{ANSWER}; kill -KILL $$", Outcome.OUT_OF_MEMORY, "was killed"),
        (f"{ANSWER}; kill -TERM $$", Outcome.INTERNAL_ERROR, "signal 15"),
        (f"{ANSWER}; exit 12", Outcome.INTERNAL_ERROR, "status 12"),
        ("exit 0", Outcome.INTERNAL_ERROR, "no valid answer"),
        (r"printf '\0\0\0\0\2\0\0\0\1\0\0\0' >&0", Outcome.INTERNAL_ERROR, "no valid answer"),
        (f"{ANSWER}; {ANSWER}", Outcome.INTERNAL_ERROR, "no valid answer"),
        (r"printf '\7\0\0\0\0\0\0\0' >&0", Outcome.INTERNAL_ERROR, "no valid answer"),
        ("exec 3<&0; sleep 20 & exit 12", Outcome.INTERNAL_ERROR, "status 12"),
        ("exec 0<&-; sleep 0.2; exit 12", Outcome.INTERNAL_ERROR, "status 12"),
    ],
)
def test_every_end_of_the_helper_is_an_outcome(leaves_no_child, script, lines, outcome, reason):
    start = time.monotonic()
    result = solve(ONE_STEP, script(lines))
    assert (result.outcome, result.plan) == (outcome, [])
    assert reason in result.reason
    assert time.monotonic() - start < 15  # one helper leaves a process behind that has the connection open


def test_a_helper_that_cannot_be_started(tmp_path):
    result = solve(ONE_STEP, tmp_path / "missing")
    assert result.outcome == Outcome.INTERNAL_ERROR
    assert "No such file" in result.reason


def test_the_helper_gets_the_whole_task_with_every_fact_of_a_list_once(tmp_path, script):
    effects = [ClassicalTask.Effect(*lists) for lists in (([1, 1], [2, 0, 2], [1]), ([], [], [2]), ([2], [1], [0, 2]))]
    operators = [ClassicalTask.Operator([0, 2], effects[:2]), ClassicalTask.Operator([], effects[2:])]
    numbers = [3, 2, 0, 1, 1, 2, 2]  # the facts, two that hold, one that has to, two operators
    numbers += [2, 0, 2, 2, 1, 1, 2, 2, 0, 1, 1, 0, 0, 1, 2]  # two preconditions, two effects
    numbers += [0, 1, 1, 2, 1, 1, 2, 0, 2]
    sent = struct.pack(f"=qq{len(numbers)}i", len(numbers), 3, *numbers)
    helper = script(f"head -c {len(sent)} <&0 >'{tmp_path}/task'; {ANSWER}")
    run = _core.Run()
    run.deadline.start(20)
    assert FfProcessPlanner(str(helper)).solve(ClassicalTask(3, [0, 1, 0], [2, 2], operators), run.deadline).plan == [1]
    assert (tmp_path / "task").read_bytes() == sent


def test_an_answer_that_comes_in_pieces(script):
    first, others = r"printf '\0' >&0", r"printf '\0\0\0\1\0\0\0\1\0\0\0' >&0"
    assert solve(ONE_STEP, script(f"{first}; sleep 0.1; {others}")).plan == [1]


def test_the_helper_does_not_see_the_environment(script, monkeypatch):
    monkeypatch.setenv("SETTING", "1")
    assert solve(ONE_STEP, script(f'[ "$SETTING" ] || {ANSWER}')).plan == [1]


def test_output_of_the_helper_reaches_nobody(script, capfd):
    result = solve(ONE_STEP, script(f"echo noise; {ANSWER}; echo noise"))
    assert (result.outcome, result.plan) == (Outcome.PLAN, [1])
    assert capfd.readouterr() == ("", "")


@pytest.mark.parametrize(
    "problem, reason",
    [
        ((2, [2], [1], []), "the task has no fact 2"),
        ((2, [0], [-1], []), "the task has no fact -1"),
        ((2, [0], [1], [([0, 3], [1], [0])]), "the task has no fact 3"),
        ((2, [0], [1], [([], [], []), ([0], [-2], [0])]), "the task has no fact -2"),
        ((2, [0], [1], [([0], [1], [2])]), "the task has no fact 2"),
        ((2, [0], [1], [([0], [1], [0], [9])]), "the task has no fact 9"),
        ((-64, [], [], []), "the task has a negative number of facts"),
    ],
)
def test_an_invalid_task_is_an_error(problem, reason):
    result = solve(problem)
    assert (result.outcome, result.reason) == (Outcome.INTERNAL_ERROR, reason)


@LIMITS_MEMORY
def test_a_search_that_runs_out_of_memory(script):
    result = solve(endless(facts=100_000), script(f"ulimit -v 50000; exec '{HELPER}'"))
    assert (result.outcome, result.reason) == (Outcome.OUT_OF_MEMORY, "the FF helper ran out of memory")


def test_the_deadline_ends_a_search(leaves_no_child):
    result = solve(endless(), seconds=0.2)
    assert (result.outcome, result.reason) == (Outcome.INTERRUPTED, "the time limit was reached")


def test_the_deadline_ends_a_helper_that_only_closes_the_connection(leaves_no_child, script):
    start = time.monotonic()
    helper = script("trap '' TERM; exec 0<&-; exec sleep 20")
    assert solve(ONE_STEP, helper, seconds=0.2).outcome == Outcome.INTERRUPTED
    assert time.monotonic() - start < 15


def test_the_deadline_ends_a_helper_that_does_not_read_the_task(leaves_no_child, script):
    facts = list(range(1 << 18))  # too many for the connection
    start = time.monotonic()
    result = solve((len(facts), facts, [], []), script("exec sleep 20"), seconds=0.2)
    assert result.outcome == Outcome.INTERRUPTED
    assert time.monotonic() - start < 15


def test_a_helper_that_ends_before_it_has_read_the_task(script):
    facts = list(range(1 << 18))  # too many for the connection
    previous = signal.signal(signal.SIGPIPE, signal.SIG_DFL)  # Python ignores it, but its user may want it back
    try:
        result = solve((len(facts), facts, [], []), script("exit 12"))
    finally:
        signal.signal(signal.SIGPIPE, previous)
    assert "status 12" in result.reason


def test_signals_all_the_time_do_not_disturb_a_search(leaves_no_child):
    """They interrupt system calls, also the one that waits for the end of a helper that has been killed."""
    previous = signal.signal(signal.SIGALRM, lambda *_: None)
    signal.setitimer(signal.ITIMER_REAL, 1e-4, 1e-4)
    try:
        assert solve(ONE_STEP).plan == [1]
        assert solve(endless(facts=100_000), seconds=0.3).outcome == Outcome.INTERRUPTED
    finally:
        signal.setitimer(signal.ITIMER_REAL, 0)
        signal.signal(signal.SIGALRM, signal.SIG_IGN)  # drops a last signal that is still on its way
        signal.signal(signal.SIGALRM, previous)


def test_an_exception_of_a_signal_handler_ends_a_search(leaves_no_child):
    class Stop(Exception):
        pass

    def stop(*_):
        raise Stop

    previous = signal.signal(signal.SIGALRM, stop)
    signal.setitimer(signal.ITIMER_REAL, 0.1)
    try:
        with pytest.raises(Stop):
            solve(endless(), seconds=20)
    finally:
        signal.signal(signal.SIGALRM, previous)


def test_ctrl_c_is_for_the_caller_alone():
    """The terminal sends it to the process group; a caller whose handler goes on must find its helper alive."""
    script = """
from python.test_ff_process_planner import *
signal.signal(signal.SIGINT, lambda *_: None)
signal.signal(signal.SIGALRM, lambda *_: os.killpg(0, signal.SIGINT))
signal.setitimer(signal.ITIMER_REAL, 0.1)
print(solve(endless(), seconds=0.4).outcome.name)
"""
    environment = os.environ | {"PYTHONPATH": os.pathsep.join(sys.path)}
    command = [sys.executable, "-c", script]
    assert subprocess.check_output(command, env=environment, start_new_session=True, text=True) == "INTERRUPTED\n"


def test_helpers_do_not_inherit_the_connections_of_others(script, tmp_path):
    count_descriptors = script("exit $(ls /dev/fd | wc -l)")
    waiting = script(f"cd {tmp_path}; mkdir running-$$; until [ -e end ]; do sleep 0.01; done; exit 7", "waiting")
    alone = solve(ONE_STEP, count_descriptors).reason
    with ThreadPoolExecutor() as pool:
        others = [pool.submit(solve, ONE_STEP, waiting, seconds=60) for _ in range(3)]
        while len(list(tmp_path.glob("running-*"))) < 3 and not any(other.done() for other in others):
            time.sleep(0.01)
        try:
            assert solve(ONE_STEP, count_descriptors).reason == alone
        finally:
            (tmp_path / "end").touch()
        assert ["status 7" in other.result().reason for other in others] == [True] * 3


def test_a_caller_without_standard_input():
    stdin = os.dup(0)
    os.close(0)
    try:
        assert solve(ONE_STEP).plan == [1]
        with pytest.raises(OSError, match="Bad file descriptor"):
            os.fstat(0)  # the connection got this number, and it is closed again
    finally:
        os.dup2(stdin, 0)
        os.close(stdin)


def test_the_descriptors_of_the_caller_stay_as_they_are(tmp_path):
    def flags():
        found = {}
        for descriptor in range(256):
            with suppress(OSError):
                found[descriptor] = [fcntl.fcntl(descriptor, command) for command in (fcntl.F_GETFD, fcntl.F_GETFL)]
        return found

    inheritable = os.get_inheritable(0)
    os.set_inheritable(0, True)  # as in any program, but pytest can have changed it
    try:
        before = flags()
        assert solve(ONE_STEP).outcome == Outcome.PLAN
        assert solve(ONE_STEP, seconds=0).outcome == Outcome.INTERRUPTED
        assert solve(ONE_STEP, tmp_path / "missing").outcome == Outcome.INTERNAL_ERROR
        assert flags() == before
    finally:
        os.set_inheritable(0, inheritable)


def first_free_descriptor() -> int:
    descriptor = os.dup(0)
    os.close(descriptor)
    return descriptor


@pytest.mark.parametrize(
    "limited, limit, outcome, reason",
    [
        pytest.param(
            resource.RLIMIT_NOFILE,
            first_free_descriptor,
            Outcome.INTERNAL_ERROR,
            "Too many open files",
            marks=LIMITS_DESCRIPTORS,
        ),
        pytest.param(resource.RLIMIT_AS, int, Outcome.OUT_OF_MEMORY, "Cannot allocate memory", marks=LIMITS_MEMORY),
    ],
)
def test_a_caller_at_its_limits(limited, limit, outcome, reason):
    limits = resource.getrlimit(limited)
    resource.setrlimit(limited, (limit(), limits[1]))
    try:
        result = solve(ONE_STEP)
    finally:
        resource.setrlimit(limited, limits)
    assert result.outcome == outcome
    assert reason in result.reason


@pytest.mark.timeout(60)
def test_a_caller_that_ignores_its_children(leaves_no_child, script):
    """On macOS, waiting for one of them can last until the last one has ended."""
    with subprocess.Popen(["cat"], stdin=subprocess.PIPE):  # ends with this process at the latest
        previous = signal.signal(signal.SIGCHLD, signal.SIG_IGN)
        try:
            assert solve(ONE_STEP).plan == [1]
            assert solve(endless(), seconds=0.1).outcome == Outcome.INTERRUPTED
            result = solve(ONE_STEP, script("exit 12"))
            assert result.outcome == Outcome.INTERNAL_ERROR
            assert "no exit status" in result.reason
        finally:
            signal.signal(signal.SIGCHLD, previous)


def test_consecutive_searches_do_not_influence_each_other():
    """These searches got plans that miss the goal when FF ran them one after the other in one process."""
    data = json.loads(Path(__file__).with_name("data").joinpath("consecutive_searches.json").read_text())
    for search in data["searches"]:
        problem = data["tasks"][search["task"]]
        result = solve((problem["facts"], search["initial"], problem["goal"], problem["operators"]))
        state = set(search["initial"])
        for number in result.plan:
            precondition, add, delete = problem["operators"][number]
            assert set(precondition) <= state
            state = (state - set(delete)) | set(add)
        assert set(problem["goal"]) <= state


# ------------------------------------------------------------------------- the helper alone, see ff_helper/protocol.h


def message(problem, padding: int = 0) -> bytes:
    facts, initial, goal, operators = problem
    numbers = [facts, len(initial), *initial, len(goal), *goal, len(operators)]
    for precondition, add, delete in operators:
        numbers += [len(precondition), *precondition, 1, 0, len(add), *add, len(delete), *delete]
    numbers += [0] * padding
    return struct.pack(f"=qq{len(numbers)}i", len(numbers), len(operators), *numbers)


@contextmanager
def start_helper(connection: socket.socket) -> Iterator[subprocess.Popen]:
    """The helper inherits a signal mask and dispositions that must not matter. If it does not end, it is killed."""
    mask = signal.pthread_sigmask(signal.SIG_BLOCK, [signal.SIGALRM])
    try:
        helper = subprocess.Popen([HELPER], stdin=connection.fileno(), restore_signals=False)
    finally:
        signal.pthread_sigmask(signal.SIG_SETMASK, mask)
    with helper:
        try:
            yield helper
        finally:
            helper.kill()


@pytest.mark.parametrize(
    "sent, status",
    [
        pytest.param(message(ONE_STEP)[:-1], 10, id="the task is not complete"),
        pytest.param(struct.pack("=qq3i", 3, 0, 1, 5, 0), 11, id="a list is longer than the task"),
        pytest.param(struct.pack("=qq3i", 3, 0, 1, -1, 0), 11, id="a list has a negative length"),
        pytest.param(struct.pack("=qq3i", 3, 0, 1, 0, 0), 11, id="the number of operators is missing"),
        pytest.param(struct.pack("=qq", 0, (1 << 31) - 1), 11, id="as many effects as there can be, but no task"),
        pytest.param(message(endless()), 12, id="the caller is gone during the search"),
        pytest.param(struct.pack("=qq", 0, 1 << 31), 13, id="nobody reads the answer"),
    ],
)
def test_the_exit_status_tells_what_went_wrong(sent, status):
    ours, theirs = socket.socketpair()
    with ours:
        ours.sendall(sent)
    with theirs, start_helper(theirs) as helper:  # starts late, so that it finds the connection closed
        assert helper.wait(10) == status


def test_an_answer_whose_last_byte_cannot_be_written(tmp_path):
    """With a file as the connection, a limit on its size cuts a write short and refuses the next one."""
    too_many_effects = struct.pack("=qq", 0, 1 << 31)
    connection = tmp_path / "connection"
    connection.write_bytes(too_many_effects)
    size = len(too_many_effects) + struct.calcsize("=ii") - 1
    with connection.open("r+b") as stdin:
        helper = subprocess.run(
            [HELPER],
            stdin=stdin,
            restore_signals=False,
            preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_FSIZE, (size, size)),
        )
    assert connection.stat().st_size == size
    assert helper.returncode == 13


def test_the_number_of_effects_has_a_limit():
    ours, theirs = socket.socketpair()
    with ours, theirs, start_helper(theirs) as helper:
        ours.sendall(struct.pack("=qq", 0, 1 << 31))
        theirs.close()
        assert ours.makefile("rb").read() == struct.pack("=ii", 2, 0)
        assert helper.wait(10) == 0


@pytest.fixture
def adopts_orphans():
    """Where that is possible, a helper whose caller dies becomes a child of this process instead of process 1."""
    if sys.platform != "linux":
        yield
        return
    prctl, set_child_subreaper = ctypes.CDLL(None).prctl, 36
    prctl(set_child_subreaper, 1)
    yield
    prctl(set_child_subreaper, 0)


@pytest.mark.parametrize("missing", [0, 4], ids=["during the search", "before the end of the task"])
def test_the_helper_does_not_outlive_its_caller(missing, adopts_orphans):
    """Also not if some other process, here this one, still has the caller's end of the connection."""
    ours, theirs = socket.socketpair()
    call = "import subprocess, sys; run = subprocess.Popen(sys.argv[1]); print(run.pid, flush=True); run.wait()"
    command = [sys.executable, "-c", call, str(HELPER)]
    with ours, theirs, subprocess.Popen(command, stdin=theirs.fileno(), stdout=subprocess.PIPE) as caller:
        assert caller.stdout
        helper = int(caller.stdout.readline())
        theirs.close()
        task_message = message(endless(), padding=1 << 18)  # does not fit in the connection
        ours.sendall(task_message[: len(task_message) - missing])  # returns when the helper has started
        assert select.select([ours], [], [], 0.5) == ([], [], [])
        caller.kill()
        ours.settimeout(10)
        try:
            assert ours.recv(1) == b""
        finally:
            with suppress(OSError):  # it is not a child of this process everywhere
                os.kill(helper, signal.SIGKILL)
                os.waitpid(helper, 0)


def test_a_helper_that_is_slow_to_read_the_task():
    """It looks for its caller while a part of the task is waiting to be read."""
    ours, theirs = socket.socketpair()
    task_message = message(ONE_STEP, padding=1 << 18)  # does not fit in the connection
    with ours, theirs, start_helper(theirs) as helper:
        theirs.close()
        ours.sendall(task_message[:-4])  # returns when the helper has started
        helper.send_signal(signal.SIGSTOP)
        os.waitpid(helper.pid, os.WUNTRACED)
        ours.sendall(task_message[-4:])
        time.sleep(0.3)
        helper.send_signal(signal.SIGCONT)
        assert ours.makefile("rb").read() == struct.pack("=iii", 0, 1, 1)
        assert helper.wait(10) == 0


def test_a_task_that_comes_byte_by_byte():
    ours, theirs = socket.socketpair()
    with ours, theirs, start_helper(theirs) as helper:
        for byte in message(ONE_STEP):
            ours.sendall(bytes([byte]))
            while select.select([theirs], [], [], 0)[0] and helper.poll() is None:
                pass  # the helper has not read it yet
        theirs.close()
        assert ours.makefile("rb").read() == struct.pack("=iii", 0, 1, 1)
        assert helper.wait(10) == 0


def test_an_answer_that_is_read_late():
    """The helper looks for its caller while it writes, which can cut the answer into pieces."""
    steps = 3000  # each has a number of its own in the answer
    ours, theirs = socket.socketpair()
    theirs.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 1024)  # the answer does not fit in the connection
    with ours, theirs, start_helper(theirs) as helper:
        theirs.close()
        ours.sendall(message((steps + 1, [0], [steps], [([i], [i + 1], [i]) for i in range(steps)])))
        assert select.select([ours], [], [], 10)[0]
        time.sleep(0.3)
        assert ours.makefile("rb").read() == struct.pack(f"=ii{steps}i", 0, steps, *range(steps))
        assert helper.wait(10) == 0
