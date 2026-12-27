<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# up-cpor

> **Version 2 is being built on the branch `cpp-migrate`.** Until it is merged, there are no wheels, and the command that
> builds from source needs `@cpp-migrate` at its end. The previous C# planner is the tag `archive/master-csharp`.

Planners for agents that do not know everything about their initial state, for
[unified-planning](https://github.com/aiplan4eu/unified-planning):

* **CPOR** plans offline. It computes a complete contingent plan: a graph of actions that branches on what the agent
  observes (Maliah, Komarnitski and Shani,
  [Computing Contingent Plan Graphs using Online Planning](https://doi.org/10.1145/3488903), TAAS 2022).
* **SDR** plans online. It gives one action at a time and learns from what is observed (Brafman and Shani,
  [Replanning in Domains with Partial Information and Sensing Actions](https://doi.org/10.1613/jair.3711), JAIR 2012).

Both reduce the problem to classical planning problems. These are solved by the FF planner that comes with the package,
or by any classical planner of unified-planning.

## Installation

You need Python 3.11 to 3.14 on Linux (x86_64, aarch64) or macOS (arm64, x86_64), and git, which pip needs for
unified-planning. Install a wheel from the [releases](https://github.com/CLAIR-LAB-TECHNION/up-cpor/releases), or build
from source with a C++17 compiler:

```bash
pip install git+https://github.com/CLAIR-LAB-TECHNION/up-cpor
```

The package is not on PyPI, because it needs a version of unified-planning that is not there either.

## Usage

The examples solve a problem that was read from PDDL. One that was built with unified-planning's `ContingentProblem`
works as well.

```python
from unified_planning.io import PDDLReader

problem = PDDLReader().parse_problem("domain.pddl", "problem.pddl")
```

The engines are registered with unified-planning first:

```python
from unified_planning.shortcuts import get_environment

factory = get_environment().factory
factory.add_engine("CPORPlanning", "up_cpor.engine", "CPORImpl")
factory.add_engine("SDRPlanning", "up_cpor.engine", "SDRImpl")
factory.add_meta_engine("MetaCPORPlanning", "up_cpor.engine", "CPORMetaEngineImpl")
factory.add_meta_engine("MetaSDRPlanning", "up_cpor.engine", "SDRMetaEngineImpl")
```

### Offline

```python
from unified_planning.shortcuts import OneshotPlanner

with OneshotPlanner(name="CPORPlanning", params={"random_seed": 1}) as planner:
    result = planner.solve(problem, timeout=60)
    print(result.status, result.plan)
```

The result has a plan, or a status and a log message that say why there is none. A conformant problem, which has no
sensing actions, is solved in the same way; its plan is a `ContingentPlan` without branches.

### Online

```python
from unified_planning.shortcuts import ActionSelector

from up_cpor.simulator import SDRSimulator

with ActionSelector(name="SDRPlanning", problem=problem) as planner:
    environment = SDRSimulator(problem)
    while (action := planner.get_action()) is not None:
        observation = environment.apply(action)
        planner.update(observation)
    assert environment.is_goal_reached()
```

`get_action()` returns None when the goal is known to hold. If there is no action to give, it raises an
`up_cpor.engine.ActionSelectionError` with the status and the reason. `update()` takes the observed fluent with its value
after a sensing action, and `{}` after any other action. If the action is declared to observe `Not(fluent)`, that is
still the value of `fluent`, and so are the observations in a plan.

`SDRSimulator` executes the actions from an initial state that its `random_seed` selects, or that is given as `world`.
unified-planning's own simulated environment can take its place, except for some problems, such as those with an action
that observes a negation:

```python
from unified_planning.model.contingent import SimulatedExecutionEnvironment

with ActionSelector(name="SDRPlanning", problem=problem) as planner:
    environment = SimulatedExecutionEnvironment(problem)
    while (action := planner.get_action()) is not None:
        planner.update(environment.apply(action))
```

### With another classical planner

The two meta-engines use any classical planner that is installed for unified-planning, for example Fast Downward
(`pip install up-fast-downward`):

```python
with OneshotPlanner(name="MetaCPORPlanning[fast-downward]") as planner:
    result = planner.solve(problem)

with ActionSelector(name="MetaSDRPlanning[fast-downward]", problem=problem) as planner:
    action = planner.get_action()
```

A solve makes tens to thousands of calls to the classical planner. FF needs a few milliseconds for each, others much
longer.

### On the command line

```bash
up-cpor-run domain.pddl problem.pddl --timeout 60
up-cpor-run domain.pddl problem.pddl --online --world-seed 3
```

## What to expect

* **Problems.** Contingent and conformant problems with deterministic actions and exact sensing. Actions may have
  conditional effects, and conditions may be any formula with quantifiers and equality over Boolean fluents. A sensing
  action observes one fluent and has no effects;
  [docs/DECISIONS.md](docs/DECISIONS.md#one-observed-fluent-per-sensing-action) says how to split others. Numbers, costs
  and time are not supported.
* **Guarantee.** Every problem that has a solution and no dead ends is solved, given time and memory;
  [docs/GUARANTEE.md](docs/GUARANTEE.md) has the exact statement and the proof.
* **No solution.** The planner cannot prove that a problem has none, and it does not search for a way around dead ends.
  It then ends with `UNSOLVABLE_INCOMPLETELY`, or runs until its `timeout`; without one, that can take very long.
* **Repeatable.** The same `random_seed` gives the same plan.
* **Results.** [docs/EVALUATION.md](docs/EVALUATION.md) has what was measured on every benchmark problem, and
  [docs/DECISIONS.md](docs/DECISIONS.md) the reasons why the planner is built the way it is.
* **Threads.** Other threads go on while one plans. To plan at the same time, each needs an engine of its own and
  problems of an `Environment` of its own, for example from `PDDLReader(Environment())`.
* **Different from the papers:** CPOR reuses finished parts of a plan only in problems in which hidden facts do not
  change. Here this is decided at every action, so it works in more problems. This is the largest of several departures
  from the published algorithms; [docs/DECISIONS.md](docs/DECISIONS.md#how-the-test-for-reuse-differs-from-the-paper)
  gives the reasons.
* **Left out of the papers:** non-deterministic actions with the detection of cycles (CPOR §5.7), and the variants of SDR
  that prefer to sense (SDR §5.4.1).

## Finding out what the planner does

The engine parameter `verbosity`, from 1 to 3, reports the classical plans, the branches and the questions about what is
known to the logger `up_cpor` and to the `output_stream` of `solve()`; `trace_path` names a file for the same as JSON.
`result.metrics` has counters and the time of each stage. The functions of `up_cpor.dump` show the ground problem, a plan
graph, and what is known after a history of actions and observations. [CONTRIBUTING.md](CONTRIBUTING.md) says how to
build, test and debug the code.

[notebooks/](notebooks) has a worked example.

## Credits and licence

[AUTHORS.md](AUTHORS.md) names the authors of the algorithms, of the original planner in C# and of this implementation.
To cite the package, see [CITATION.cff](CITATION.cff).

up-cpor is licensed under the GNU General Public License, version 3 or later. [NOTICE](NOTICE) lists what comes from
elsewhere, first of all FF v2.3 by Jörg Hoffmann.
