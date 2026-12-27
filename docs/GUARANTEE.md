<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# What the planner guarantees

> If a problem has a solution and no dead ends, `solve()` of the offline planner returns a valid plan, given enough
> time and memory, the bundled classical planner and no timeout. The online planner reaches the goal in every
> environment that behaves as the problem says.

*Belief* means the set of states that are possible after a history of actions and observations. A belief is
*reachable* if applicable actions and possible observations lead to it. A *dead end* is a reachable belief from which
no contingent plan reaches the goal (CPOR §2.3). A plan is *valid* if in every initial state every action it executes
is applicable and the goal holds at the end. A conformant problem is one without sensing actions; nothing below treats
it differently.

A problem with a solution but with dead ends may end without a plan: the planner commits to actions that are safe, not
to actions that can be undone. The guarantee does not cover other classical planners, which need not be complete.

This is stronger than Theorem 4.1 of the CPOR paper, which assumes an online planner that is sound and complete. SDR as
it was published is not complete, because its sample does not have to grow (SDR §5.2).

## What the proof rests on

1. **Belief queries are exact.** `Belief::entails` and `Belief::witness` give the answer for the whole belief or throw.
2. **The translation is exact.** The plans of `KnowledgeTranslation` for worlds *W* with first world *s′* are the action
   sequences that, with the observations that *s′* produces, are applicable and reach the goal in every world of *W*
   that these observations do not refute.
3. **The classical planner is complete.** FF's best-first search goes through all states that it cannot prove useless,
   remembers those it has met, and has no limit. It drops a state only if the goal is out of reach even when nothing is
   ever deleted. There are finitely many states, so it finds a plan or proves that there is none.
4. **Witnesses accumulate.** A world in which a plan failed is planned for until an observation refutes it
   (`Situation`).
5. **Reuse is sound.** A finished part of the graph is reused only where it is a valid plan (`ClosedNodes`).

Everything is numbered with at most 32 bits: facts, formulas, the nodes of a plan, and the facts, operators and effects
of a classical task. A problem that needs more numbers ends without a plan, and the reason that is reported says so.

## The proof

**The classical search never fails.** Every action that the planner executes has a precondition that holds in the whole
belief, and both outcomes of every sensing action it plans are possible. So every belief it plans in is reachable,
and has a contingent plan π. Let *W* be the worlds of the translation, which are all possible, and follow π with the
observations that *s′* produces. This gives an action sequence that is applicable in every world of *W* as long as the
world agrees with the observations, and at whose end the goal holds in those that still do. By 2 it is a plan of the
translation, and by 3 the search finds one.

**Every failure adds a new witness.** The planner stops following a plan when a precondition, or at the end the goal, is
not known. By 1 it then has a possible world *w* in which the condition is false. Suppose that *w* was among the worlds
the plan was made for. Since *w* is still possible, it agrees with all observations so far, and *s′* does as well, so
these are the observations that *s′* produces. A sensing action that was skipped because its outcome was known shows the
same in *w* and in *s′*. So *w* was never refuted, and by 2 the condition holds in it, which is a contradiction.

**Failures come to an end.** Call an observation informative if its outcome was not known; only such ones are planned.
By 4, the witnesses at a point of a branch contain all those that were added since the last observation, and each of
these is new. There are no more of them than initial states of the belief. So between two observations there are finitely many
failures, and between two failures finitely many actions, because a plan is finite.

**Every branch ends.** Both outcomes of such an observation exclude at least one initial state that was possible before.
There are finitely many initial states, so a branch has finitely many observations. With the last step, it has finitely
many nodes, and it can only end where the goal is known or where a finished part of the graph takes over, which is
finite as well. As every node has at most two successors, the whole graph is finite.

**The plan is valid.** Every action was checked against the whole belief, every branch ends where the goal holds in the
whole belief, and both outcomes of every observation are covered. By 5 this stays true where parts are shared.

**Online** the same steps hold for the one branch that the environment produces.

## Why reuse is sound

Let a finished plan τ have the requirements *K*, *H* and *O* that `ClosedNodes` computes, after CPOR §5.4 to §5.6. Let
*b* be a belief in which every literal of *K* is known and in which the observations *o* prove *l*, for every *l* and
every *o* ∈ *O(l)*. Then τ is valid in *b*. It does not matter whether the facts in *H* are known in *b*, but *H*
contains every fact that occurs in *O*. The proof is by induction over τ:

* **The goal** follows from *K*.
* **An action *a* followed by τ′.** Its precondition follows from *K*. So does what *a* does to the facts that τ′
  depends on: it makes or leaves true every literal of *K(τ′)*, and leaves alone every fact in *H(τ′)*, so also every
  fact in *O(τ′)*. So all literals of *K(τ′)* are known after *a*. And what observations prove before *a* about facts in
  *O(τ′)*, they prove after it, because these facts are the same.
* **A sensing action with observed literal *q* followed by τ′.** Its precondition follows from *K*. If *q* is possible
  in *b*, consider a literal *l* of *K(τ′)*. It is *q* itself, or it is in *K*, or {*q*} or a subset of it is in *O(l)*
  and *q* proves it. It is not ¬*q*, because τ would have no requirements then. If *o′* is in *O(τ′)* for *l*, then a
  subset of *o′* ∪ {*q*} is in *O* for *l*, so *q* and *o′* prove *l*, because more observations prove no less.

A finished plan can contain parts that were reused before. The proof does not ask how τ was made, so it covers them.
