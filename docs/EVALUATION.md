<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# What was measured

Results of up-cpor at commit `4c2c4e5`, next to those of the two planners before it: the *earlier native planner* is the
tag `baseline/trunk`, the *C# planner* is commit `6463f08`. [DECISIONS.md](DECISIONS.md) has the experiments behind the
design.

## How

* Every problem was solved with five seeds from an installed wheel, all other parameters at their defaults, in a process
  of its own with at most 24 GB of memory and 30 minutes (10 for the probes). Twenty runs at a time shared one machine
  with an AMD EPYC 9654.
* Every plan was executed by an independent validator, `benchmarks/harness/validator.py`, in every possible initial
  state.
* A problem counts as solved if all five runs give a valid plan or, for one without a solution, say that no plan was
  found. *Wrong* is a plan that fails in a possible initial state, or the claim that a solvable problem has no solution.
* The C# planner was run on three of the six suites.
* The two earlier planners were run twice, with the same results. Their times are those of the first run, on the same
  machine: during the second one, from which the times of up-cpor are, it was busier, and they took 1.6 to 2.4 times as
  long on average.

To repeat it, install the package and run in `benchmarks/`:

```bash
python -m harness.driver RESULTS cpor     # benchmarks/configurations.toml has the other configurations
python -m harness.results RESULTS         # a summary for every problem
```

## Summary

| | Problems | up-cpor 2 | earlier native planner | C# planner |
| --- | --- | --- | --- | --- |
| Benchmark problems | 21 | 21 | 20 | 18 (2 wrong) |
| Conformant problems | 14 | 14 | 11 | 4 (10 wrong) |
| Further problems | 13 | 10 | 12 | — |
| Solvable and unsolvable pairs | 8 | 8 | 8 | — |
| Regressions | 12 | 10 | 5 (1 wrong) | — |
| Capability probes | 37 | 34 | 31 | 25 (5 wrong) |

* **Speed.** On the benchmark problems that both solve, `solve()` is 7 times as fast as that of the earlier native
  planner and 15 times as fast as that of the C# planner (geometric means over 20 and 18 problems). Counted from the
  start of the interpreter to its end, up-cpor was 8 times as fast as the C# planner in the first run.
* **Memory.** At most 0.33 GB, on wumpus10.
* **The same seed gives the same plan** on every benchmark problem, and also on Linux and macOS.
* **Limits.** With a `timeout` of 5 s, wumpus10 ends with `TIMEOUT` after 5.1 s; with 20 s it is just solved in time.
  With 30 MB of additional memory it ends with `MEMOUT`.

### What is not solved

* `medpks` and `medpks6` have [dead ends](DECISIONS.md#dead-ends-and-problems-without-a-solution). The earlier native
  planner solves them.
* `p32_noisy_observe`, `p36_numeric` and `p37_action_costs` need [noise, numbers and
  costs](DECISIONS.md#numbers-costs-and-noise). unified-planning cannot read the first, so it is not in the table.
* `scan`, `compound_observation` and `several_observed_fluents` have sensing actions that must be
  [split](DECISIONS.md#one-observed-fluent-per-sensing-action) first. That they are rejected is the expected result.

## Random problems

The benchmark problems alone do not test the [guarantee](GUARANTEE.md) well. So the planner was also run on ten million
small random problems with up to five hidden facts, with an exact list of all possible states to compare with. This was
one commit earlier, with the same planning code. Every 16th problem was solved with FF and the others with an exact
breadth-first search.

| Kind of problem | Problems | With a plan | With reused parts |
| --- | --- | --- | --- |
| Corridors that branch, unconditional effects | 3,000,000 | 1,470,550 | 238,309 |
| The same with conditional effects | 4,000,000 | 2,147,506 | 195,522 |
| Any actions, unconditional effects | 1,000,000 | 298,260 | 1,718 |
| Any actions, conditions and goals | 2,000,000 | 540,506 | 2,821 |

* Every plan was executed in every initial state: all are valid.
* Every problem without a plan has a dead end or no solution, by a search through all beliefs.
* Every finished part of every plan was also compared with other beliefs. It was judged to be valid there in 139 million
  cases, and it always was.
* Many problems have degenerate parts on purpose: effects that never happen, that add and delete the same fact, that are
  there twice, or that change nothing.

A smaller version of this is part of the tests: 1,000 larger problems, offline and online, with `pytest --all-problems`.

## Tests and platforms

* 176 test cases in C++ and 3,192 in Python pass. All of the C++ ones and the Python tests of single modules also pass
  with the address and undefined-behaviour sanitizers.
* Wheels for Linux and macOS on x86-64 and ARM are built and tested with Python 3.11 and 3.14.
* The nightly workflow runs all suites, and once with the newest commit of unified-planning. It passed on this commit.
* The results with other classical planners are in
  [DECISIONS.md](DECISIONS.md#any-classical-planner-of-unified-planning).

## Every problem

Times are medians of `solve()`, and the numbers of plan nodes are the least and the greatest over the five seeds.
*No plan* is the status `UNSOLVABLE_INCOMPLETELY`; it is the right answer for `p35_unsolvable`,
`unchanged_effect_is_no_evidence` and the problems whose names start with `unsolvable` or `rel-u`. “Unsolvable” is
`UNSOLVABLE_PROVEN`.

### Benchmark problems

| Problem | up-cpor 2 | earlier native planner | C# planner |
| --- | --- | --- | --- |
| blocks2 | 0.01 s, 3 nodes | 0.07 s | 0.36 s |
| blocks3 | 0.02 s, 5 nodes | 0.09 s | 0.40 s |
| blocks7 | 0.13 s, 20–30 nodes | 0.36 s | 0.86 s |
| colorballs2-2 | 0.18 s, 142–167 nodes | 1.73 s | 1.51 s |
| doors5 | 0.05 s, 46–72 nodes | 0.29 s | 0.46 s |
| doors7 | 0.11 s, 123–164 nodes | 0.79 s | 0.69 s |
| doors9 | 0.18 s, 236–317 nodes | 2.05 s | 1.26 s |
| doors11 | 0.71 s, 452–528 nodes | 4.42 s | 2.68 s |
| doors13 | 0.54 s, 709–788 nodes | 8.33 s | 6.17 s |
| doors15 | 0.81 s, 999–1,093 nodes | 15 s | 14 s |
| localize5 | 0.09 s, 85–119 nodes | 0.55 s | 2.06 s |
| medpks010 | 0.04 s, 21 nodes | 0.13 s | 0.57 s |
| unix1 | 0.03 s, 17–19 nodes | 0.12 s | 0.39 s |
| unsolvable-doors5-blocked | no plan | no plan | “unsolvable” |
| unsolvable-doors5-goal | no plan | no plan | “unsolvable” |
| viplan-cleaning-out-drawers | 0.02 s, 5–10 nodes | 0.10 s | not in 30 min |
| viplan-organizing-file-cabinet | 0.10 s, 33–82 nodes | 0.35 s | 12 s |
| viplan-putting-away-toys | 0.05 s, 17–29 nodes | 0.21 s | 1.48 s |
| viplan-sorting-books | 0.01 s, 4–8 nodes | 0.07 s | 0.42 s |
| wumpus05 | 0.10 s, 71–196 nodes | 1.39 s | **wrong** (5 of 5) |
| wumpus10 | 18 s, 7,445–13,624 nodes | not in 30 min | **wrong** (5 of 5) |

### Conformant problems

| Problem | up-cpor 2 | earlier native planner | C# planner |
| --- | --- | --- | --- |
| bomb-in-toilet4 | 0.01 s, 7 nodes | 0.10 s | **wrong** (5 of 5) |
| bomb-in-toilet32 | 0.07 s, 63 nodes | no plan | **wrong** (5 of 5) |
| cube3 | 0.01 s, 6 nodes | 0.14 s | **wrong** (5 of 5) |
| cube9-center | 0.04 s, 51–77 nodes | 0.55 s | **wrong** (5 of 5) |
| dispose3 | 0.03 s, 45–51 nodes | 0.12 s | **wrong** (5 of 5) |
| dispose5-3 | 0.22 s, 714–735 nodes | no plan | **wrong** (5 of 5) |
| ring3 | 0.01 s, 8–10 nodes | 0.09 s | **wrong** (5 of 5) |
| ring8 | 0.02 s, 26–49 nodes | 0.16 s | **wrong** (5 of 5) |
| safe40 | 0.09 s, 40 nodes | no plan | **wrong** (5 of 5) |
| uts10 | 0.02 s, 20–27 nodes | 0.11 s | **wrong** (5 of 5) |
| viplan-cleaning-out-drawers-conformant | 0.02 s, 6 nodes | 0.14 s | 0.38 s |
| viplan-organizing-file-cabinet-conformant | 0.06 s, 19–24 nodes | 0.24 s | 0.75 s |
| viplan-putting-away-toys-conformant | 0.03 s, 12–19 nodes | 0.13 s | 0.51 s |
| viplan-sorting-books-conformant | 0.01 s, 4–7 nodes | 0.07 s | 0.34 s |

### Further problems

| Problem | up-cpor 2 | earlier native planner | C# planner |
| --- | --- | --- | --- |
| bomb | 0.02 s, 7–9 nodes | 0.08 s | — |
| bomb8 | 0.03 s, 14–20 nodes | 0.10 s | — |
| elog | 0.03 s, 45–57 nodes | 0.12 s | — |
| elog3 | 0.08 s, 151–195 nodes | 0.23 s | — |
| grid | 0.01 s, 4 nodes | 0.07 s | — |
| keys | 0.02 s, 19 nodes | 0.10 s | — |
| lights | 0.02 s, 8–14 nodes | 0.10 s | — |
| medpks | no plan | 0.08 s | — |
| medpks6 | no plan | 0.10 s | — |
| rocks | 0.01 s, 8–10 nodes | 0.09 s | — |
| rocks6 | 0.03 s, 35–49 nodes | 0.15 s | — |
| scan | rejected | not checkable | — |
| unix9 | 0.06 s, 47–51 nodes | 0.21 s | — |

### Solvable and unsolvable pairs

| Problem | up-cpor 2 | earlier native planner | C# planner |
| --- | --- | --- | --- |
| rel-s-medical | 0.01 s, 7 nodes | 0.08 s | — |
| rel-s-sense-bomb | 0.01 s, 5 nodes | 0.12 s | — |
| rel-u-doors7-blocked | no plan | no plan | — |
| rel-u-doors7-static | no plan | no plan | — |
| rel-u-doors9-blocked | no plan | no plan | — |
| rel-u-medical-nocure | no plan | no plan | — |
| rel-u-nosense-bomb | no plan | no plan | — |
| rel-u-useless-sensor | no plan | no plan | — |

### Regressions

| Problem | up-cpor 2 | earlier native planner | C# planner |
| --- | --- | --- | --- |
| add_beats_delete | 0.01 s, 4 nodes | no plan | — |
| compound_observation | rejected | exception | — |
| contradictory_effect | 0.01 s, 5 nodes | 0.20 s | — |
| disjunctive_effect_condition | 0.01 s, 1 node | 0.07 s | — |
| history_dependent_reuse | 0.01 s, 6 nodes | 0.07 s | — |
| member_only_negated | 0.01 s, 3 nodes | **wrong** (5 of 5) | — |
| observed_negation | 0.01 s, 3 nodes | no plan | — |
| oneof_member_with_value | 0.01 s, 3 nodes | 0.07 s | — |
| oneof_negated_member | 0.01 s, 3 nodes | no plan | — |
| quantifier_without_instances | 0.01 s, 1 node | exception | — |
| several_observed_fluents | rejected | exception | — |
| unchanged_effect_is_no_evidence | no plan | no plan | — |

### Capability probes

| Problem | up-cpor 2 | earlier native planner | C# planner |
| --- | --- | --- | --- |
| p01_base | 0.01 s, 6 nodes | 0.08 s | 0.35 s |
| p02_untyped | 0.01 s, 6 nodes | 0.08 s | 0.35 s |
| p03_hier_types | 0.01 s, 6 nodes | 0.08 s | 0.35 s |
| p04_deep_types | 0.01 s, 7 nodes | 0.08 s | 0.35 s |
| p05_constants | 0.01 s, 8 nodes | 0.08 s | 0.35 s |
| p06_neg_pre_known | 0.01 s, 6 nodes | 0.07 s | **wrong** (5 of 5) |
| p07_neg_pre_hidden | 0.01 s, 6 nodes | 0.08 s | 0.36 s |
| p08_disj_pre | 0.01 s, 6 nodes | 0.08 s | 0.35 s |
| p09_equality_neg | 0.01 s, 5 nodes | 0.08 s | 0.35 s |
| p10_equality_pos | 0.01 s, 6 nodes | 0.08 s | 0.35 s |
| p11_forall_pre | 0.01 s, 7 nodes | 0.08 s | 0.35 s |
| p12_exists_pre | 0.01 s, 6 nodes | rejected | rejected |
| p13_imply_pre | 0.01 s, 7 nodes | 0.08 s | exception |
| p14_nested_quant_pre | 0.01 s, 7 nodes | rejected | rejected |
| p15_cond_eff_conformant | 0.01 s, 5 nodes | 0.08 s | **wrong** (5 of 5) |
| p16_cond_eff_sensing | 0.01 s, 6 nodes | 0.09 s | 0.35 s |
| p17_cond_eff_neg_cond | 0.01 s, 7 nodes | 0.08 s | 0.35 s |
| p18_cond_eff_disj_cond | 0.01 s, 6 nodes | 0.09 s | 0.36 s |
| p19_forall_eff | 0.01 s, 7 nodes | 0.08 s | 0.35 s |
| p20_forall_when_eff | 0.01 s, 7 nodes | 0.08 s | 0.36 s |
| p21_forall_eq_eff | 0.01 s, 5 nodes | 0.08 s | 0.35 s |
| p22_add_del_same | 0.01 s, 6 nodes | 0.08 s | **wrong** (5 of 5) |
| p23_neg_goal | 0.01 s, 8 nodes | 0.08 s | 0.35 s |
| p24_disj_goal | 0.01 s, 6 nodes | 0.08 s | **wrong** (5 of 5) |
| p25_forall_goal | 0.01 s, 8 nodes | 0.08 s | 0.35 s |
| p26_exists_goal | 0.01 s, 4 nodes | rejected | rejected |
| p27_goal_true_init | 0.00 s, 0 nodes | 0.04 s | **wrong** (5 of 5) |
| p28_or_init | 0.01 s, 6 nodes | 0.07 s | 0.35 s |
| p29_unknown_only | 0.01 s, 3 nodes | 0.06 s | 0.32 s |
| p30_two_hidden_vars | 0.02 s, 17 nodes | 0.09 s | 0.37 s |
| p31_three_way_oneof | 0.02 s, 14 nodes | 0.08 s | 0.36 s |
| p33_name_collision | 0.01 s, 3 nodes | 0.07 s | 0.32 s |
| p34_name_case | 0.01 s, 6 nodes | 0.07 s | 0.35 s |
| p35_unsolvable | no plan | no plan | “unsolvable” |
| p36_numeric | rejected | rejected | rejected |
| p37_action_costs | rejected | rejected | rejected |
