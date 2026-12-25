<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Changelog

## 2.0.0 (unreleased)

A new planner in Python and C++ replaces the one in C#. It needs no .NET or Mono.

**New**

* Every problem that has a solution and no dead ends is solved, given time and memory; [docs/GUARANTEE.md](docs/GUARANTEE.md)
  proves it. Conformant problems, which have no sensing actions, are included.
* Two meta-engines plan with any classical planner of unified-planning: `MetaCPORPlanning[...]`, which before used the
  built-in FF whatever it was given, and the new `MetaSDRPlanning[...]` for planning online.
* `timeout` and `output_stream` of `solve()` are honoured. Reaching a limit of time or memory gives the status that says so.
* The same `random_seed` gives the same plan. Other new parameters: `sample_size`, `sampler`, `reuse`, `verbosity`,
  `trace_path`.
* Conditions may contain disjunctions, quantifiers and equality everywhere, also in the effects and in the goal.

**Changed**

* The planner never says that a problem was proven to be unsolvable. Where it used `UNSOLVABLE_PROVEN`, it now answers
  `UNSOLVABLE_INCOMPLETELY` and says why it stopped.
* `get_action()` of the online engines returns None only when the goal is known to hold, and otherwise raises an
  `ActionSelectionError`.
* A sensing action must observe exactly one fluent, possibly negated, and must not have effects. Other problems are
  rejected; before, a part of them was ignored.
* The parameter `bOnline` of `CPORImpl` is gone. The online planner is `SDRImpl`.
* The package needs Python 3.11 and runs on Linux and macOS.
* The licence is GPL-3.0-or-later, because the package contains FF.
