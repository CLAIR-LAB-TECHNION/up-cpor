<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Why the planner is built the way it is

This document gives the reasons for the decisions behind up-cpor 2, what else was tried, and what was measured. The code
says what it does, and marks every departure from the papers with `Deviation:`; why it departs is written here.
[EVALUATION.md](EVALUATION.md) has the results of the finished planner, and [GUARANTEE.md](GUARANTEE.md) the proof that
several of these decisions serve.

*CPOR* is Maliah, Komarnitski and Shani (2022), *SDR* is Brafman and Shani (2012). *s′* is the sampled world whose
observations a classical plan assumes. The *earlier native planner* is the tag `baseline/trunk`, the *C# planner* is
commit `6463f08`.

**Contents:** [the experiment](#the-experiment) · [the loops](#the-loops) · [sampling](#sampling) ·
[reuse](#reuse-of-finished-parts) · [belief](#belief-tracking) · [translation](#translation-to-classical-planning) ·
[classical planners](#classical-planners) · [scope](#what-is-supported-and-what-is-not) ·
[interface](#interface-and-robustness) · [packaging](#dependencies-and-packaging)

## The experiment

Most choices in the loops were settled by one experiment: the 87 solvable problems of all suites, five seeds and 18
combinations of settings, which makes 7,830 solves. Every returned plan was executed in every initial world. No setting
gave a wrong plan, and every setting solved the same 85 problems; `medpks` and `medpks6` were never solved
([below](#dead-ends-and-problems-without-a-solution)).

Each row changes one setting of the default. The factors are geometric means, over the 85 problems, of the medians over
the seeds. *Slow problems* are the 27 that take the default 0.1 s or more.

| Setting | Time | Time, slow problems | Plan nodes | Classical calls | doors15 | wumpus10 |
| --- | --- | --- | --- | --- | --- | --- |
| **Default** | 1.00 | 1.00 | 1.00 | 1.00 | 1,016 nodes | 11,316 nodes |
| Plan again at both outcomes of an observation (CPOR Alg. 2) | 1.28 | 1.15 | 1.00 | 1.36 | 1,173 | 6,313 |
| New random choices for every sample (SDR §5.3.2) | 1.12 | 0.95 | 1.04 | 1.04 | 1,501 | 13,052 |
| Sampler `diverse` instead of `random` | 1.03 | 0.94 | 1.03 | 1.00 | 1,006 | 11,218 |
| One sampled world instead of two | 1.24 | 1.01 | 0.96 | 1.24 | 1,053 | 9,165 |
| Three sampled worlds | 1.09 | 0.96 | 1.03 | 0.97 | 942 | 10,715 |
| Look for reuse only at nodes taken from the stack (CPOR Alg. 2) ¹ | 1.13 | 1.51 | 1.18 | 1.09 | 22,121 | 23,101 |

¹ Measured with new random choices for every sample, and compared with the same setting that looks everywhere.

The runs shared one machine, 60 at a time, so times are noisy: a factor within about 0.12 of 1 is not distinguishable
from no difference. Numbers of nodes and calls do not depend on the machine.

The experiment was run before the last change of the
[rule for reuse](#whether-a-part-can-be-reused-is-decided-at-every-action), which gives seven of the problems smaller
plans and the others the same ones.

## The loops

### A plan goes on after the observation that it was made for

*CPOR Alg. 2* puts both children of a sensing action on its stack and plans again at each. Here the plan goes on at the
child that *s′* predicts, and only the other child is planned for.

* **Why.** The rest of the plan was made for exactly this child: it is applicable and reaches the goal in every sampled
  world that agrees with the observation. Planning again throws that away. It is also what SDR does online (Alg. 2,
  l. 22-24), so the offline planner now simulates the online one more closely.
* **Evidence.** 22 % less time and 26 % fewer classical calls than the printed form, and on average the same number of
  nodes. doors15 has 13 % fewer nodes.
* **Other classical planners** gain the most, because their calls are slow: with Fast Downward, doors15 went from 270 to
  117 s.
* **What it costs.** wumpus10 has 1.8 times as many nodes. The likely reason is that a plan that is continued was made
  before the observation, so it does not use what only the observation tells. It took 1.4 times as long in the
  experiment, but the same time (23 s) with 20 instead of 60 solves at once. No other problem is hit as much: the next
  is `bomb` with 1.3 times the nodes.
* **The guarantee** is not affected. Its proof is about plans that follow the observations of *s′*, wherever they stop.

### A sensing action with a known outcome is skipped

The outcome of a sensing action can follow from what is already known. Such an action is not added to the plan and not
given to the agent. CPOR §2.3 defines the plans of an online planner that way, but Alg. 2 does not check it. It also
makes the proof simpler: every observation that is made excludes at least one possible world.

FF never proposes such an action, because it would change nothing in the classical problem: none was skipped in 435
solves. The test is for other classical planners.

A consequence is that both outcomes of every sensing action given to the agent are possible, so no observation can
contradict the belief, and there is no exception for that case.

### A plan that ends without the goal is followed by another one

A plan is made for a few worlds, so all its actions can be safe and the goal still not known at its end. CPOR Alg. 2
does nothing then, and the node would stay unfinished. Here it goes back on the stack with a world in which the goal
fails, as after an action that is not safe. This happened on 21 of the 85 solved problems, among them most conformant
ones.

### Online, the goal is tested before every action

*SDR Alg. 2* executes a whole plan and then looks at the goal. Here the session tests the goal before every action, and
stops as soon as it is known. The test is a question about the belief, which takes microseconds, and it saves actions in
the real world.

### A plan is dropped before an action that is not safe

*SDR Alg. 2*, l. 14, is printed the wrong way round. It drops the plan if the negated precondition is *inconsistent*
with what is known, that is, if the action is safe. The text of SDR §5.4 and CPOR Alg. 2, l. 15, say the opposite, and
so does the code. The printed planner would never execute a safe action, and would execute the others.

### Several mechanisms of the earlier native planner are left out

It extended the papers' loop by heuristics for where to sense, a search inside the loop, fallbacks from FF to
breadth-first search, limits on replans, and more. With an exact translation and witnesses that accumulate, the plain
loop needs none of them: it solves more problems (21 instead of 20 of the benchmark problems), is faster, and can be
proven to end. The price is two problems with [dead ends](#dead-ends-and-problems-without-a-solution).

## Sampling

### Every sample prefers the same random values

*SDR §5.3.2* makes new random choices for every sample. Here each sample of a solve starts from the same state of the
random generator, so it prefers the same values for the hidden facts. Different seeds still give different samples.

* **Why.** Two branches that know nearly the same then get nearly the same sample, and from it nearly the same plan.
  More of the graph can be reused.
* **Evidence.** 11 % less time and 4 % fewer nodes on average, and 21 to 32 % fewer nodes on doors9 to doors15. On the
  slow problems alone the time is the same within the noise. With the printed loop the gain was 15 % of the time.
* **What it costs.** A preference that is unlucky for a problem stays unlucky for the whole solve. Another `random_seed`
  is the remedy.

### The default sampler is `random`

`random` is what SDR §5.3.2 describes. `diverse` makes the second world as different from the first as possible, an idea
from the C# planner. With the present loop there is no measurable difference in time or calls. (With the printed loop,
`diverse` was 13 % slower.) So the default is the one in the paper, and `diverse` stays available as a parameter,
because it does better on some problems.

### The default sample size is two

Rule: the smallest size whose time is within 5 % of the best. One world needs 24 % more classical calls, because more
plans fail, and is 24 % slower. Three worlds save 3 % of the calls but make each call larger; the total is 9 % slower.

### A sample is kept until an observation contradicts *s′*, and witnesses accumulate

*SDR Alg. 2* draws a new sample for every plan. Here a plan that fails adds the world in which it failed (the witness)
to the sample it was made for. Witnesses are kept, also after observations, for as long as they are possible.

* **Why.** SDR §5.2 notes that progress needs growing samples. Without them a planner can go around in circles: a plan
  fails in *w₁*, the next sample misses *w₁*, and its plan fails there again. With accumulating witnesses every failure
  brings a new world, and there are finitely many. The guarantee rests on this.
* **Evidence.** Sample sets stay small. In an earlier prototype they had at most 9 worlds on wumpus10 and 16 on the
  conformant problems.

## Reuse of finished parts

### Every node is tested, not only those from the stack

*CPOR Alg. 2* looks for a finished part of the graph only when it takes a node from the stack. Here every node of a plan
is tested before it is extended. Without that, doors15 has 22 times as many nodes and takes 18 times as long. The
authors' own C# code also tests every node.

### When a node is replaced, its parent is updated

*CPOR Alg. 2*, l. 10-11, updates the node that was replaced. It is no longer in the graph. If it was the last open node
below its parent, nobody would tell the parent, and nothing above it could be reused.

### How the test for reuse differs from the paper

A finished part of the graph has requirements (Alg. 4), and it is reused where they are met (Alg. 3). *K* are the
literals that must be known, *H* the facts that the part learns, and *O* the sets of observations that must prove
something. *F(n)* are the literals that were recorded as known when the action of node *n* was chosen. Some that follow
from the others can be missing. These are all the differences; the sections below give the reasons.

| The paper | Here | Effect |
| --- | --- | --- |
| Only for simple problems: a hidden fact does not change before it is revealed, and no effect depends on one (§2.1, §5.4) | [At every action](#whether-a-part-can-be-reused-is-decided-at-every-action) of a finished part, *F(n)* must prove what the action does to the facts that the rest of the part needs | Reuse in more problems, smaller graphs |
| Alg. 4, l. 20 and 23, assign the sets of one child and then those of the other. This replaces the first, and also the set that l. 16 or 18 has added for a literal that follows at once | All of them, as §5.5 describes them | [The printed version accepts wrong plans](#the-sets-of-both-children-count) |
| Alg. 4, l. 13, keeps the observed literal in *K*, and eq. 11 the literals that follow from the observation | Neither is in *K*. What follows from the observation is in *H* and *O* (§5.5) | More matches |
| Alg. 4, l. 11-12, take everything that the observation teaches (l. 12 says *p* where it must mean *l*) | Only what the rest of the part needs | More matches |
| *H* has the observed fact if a child needs its value (eq. 10, which does not say what holds otherwise), or never (Alg. 4, l. 14) | [Always](#an-observed-fact-is-always-in-h) | Needed for valid plans, costs a few matches |
| An observation is in the sets of a literal if clauses connect the two (§5.5) | If they are connected by parts of the initial condition, which can be more than clauses, or [by effects](#which-observations-count-for-a-literal) | More matches |
| All sets of observations are kept | Only those that do not contain another one. A set that both children have stays without the observation | The same answers, fewer questions |
| *K* of a goal has the goal literals in *F* (eq. 6) | All literals of the goal, which is known to hold. If the goal has disjunctions, literals of *F* that prove it | Needed where *F* misses a literal that is known |
| A precondition is a set of literals, all of which are in *K* (eq. 7 and 11; Alg. 4, l. 13 and 27) | The same. If it has disjunctions, literals of *F* that prove it; without such a proof, the part is not reused | Reuse in more problems |
| — | A part that needs the opposite of what it observes has no requirements and is not reused | Needed for valid plans |

### The sets of both children count

A small case shows what goes wrong in Alg. 4 as printed. The constraints are `c ∧ q ∧ r → p` and `¬q ∧ s → p`. A part
that was finished where *c* holds senses *q*, then *r* or *s*, and needs *p* if that is true and nothing otherwise. The
sets for *p* are {*q*, *r*} and {¬*q*, *s*}, but the printed version keeps only the second one. So it reuses the part
where *c* is false, and there it fails after observing *q* and *r*.

### Whether a part can be reused is decided at every action

In a simple problem it is always known what an action does to the facts that matter. Here this is asked at every action
of a finished part instead. If the action changes a fact that the rest of the part needs to be true or false, *F(n)*
must prove that it makes it so or leaves it so. Every fact in *H* must be left alone. The literals of *F(n)* that prove
this become requirements, and so do those that prove a precondition with a disjunction. Where there is no proof, the
part is not reused, and neither are the parts that contain it. [GUARANTEE.md](GUARANTEE.md#why-reuse-is-sound) shows
that this is enough.

* **Why.** An earlier version decided once for the whole problem. It gave up if a single action had an effect with a
  condition, or a condition with a disjunction, even if no plan used it. That was narrower than the paper, which allows
  conditions on facts that are never hidden. In a chain of independent choices, one such effect on an unused action made
  the plan grow from 33 to 6,141 nodes.
* **Evidence.** Medians over five seeds, old rule against new rule: viplan-organizing-file-cabinet 290 and 46 nodes,
  viplan-putting-away-toys 62 and 24, keys 31 and 19, viplan-cleaning-out-drawers 9 and 6, localize5 102 and 97, lights
  15 and 14. viplan-sorting-books changes with two of the seeds. All other problems have the same plans as before. The
  plans of ten million random problems were all valid.
* **A trap.** A finished part can observe *q* and then need ¬*q* if that outcome was impossible where the part was made.
  An early draft forgot that requirement, because the observed fact leaves *K*, and gave a wrong plan on one of 400,000
  random problems. Such a part is not reused.
* **What is still not reused.** Parts above an action that changes a needed fact depending on something that is hidden
  at that point, such as most of localize5. The observations would have to be carried through the action. CPOR §5.6
  leaves this out as well.
* **One proof is enough, but others are not looked for.** If a condition has a disjunction, the first part of it that is
  known to be true counts. A node where only another part is true is not recognised.

### Which observations count for a literal

* **Effects connect facts too.** With a conditional effect, an observation can tell about a fact that no clause connects
  it to: a light that is on if one of several switches is. Without this rule the observation was left out, and a part
  did not even fit a node that knows exactly the same. With 8 switches the plan had 1,029 nodes, with the rule it has
  33. The condition of an effect does not count if all its facts have a value that is given for the initial state and
  never becomes hidden, because one such fact could connect everything.
* **A set that both outcomes of an observation have stays without it,** because it proves the literal either way.
  Otherwise the number of sets can double with every observation. On wumpus10 the largest number of sets falls from
  34,023 to 9,695 and the time from 35 to 28 s, with the same plan.
* **The number of sets can still grow exponentially,** which CPOR §5.5 says as well. It takes a plan that senses
  different facts after the two outcomes, again and again, and that needs a literal at the end that all of them could
  tell about: 94 nodes can have 8,192 sets. On the benchmark problems, computing all requirements takes at most 1 s, on
  wumpus10.

### An observed fact is always in *H*

*H* has two uses, and only one of them matters for whether plans are valid.

* **An action must leave the facts in *H* alone.** This is needed. Let *q* imply *p*, and ¬*q* imply *r*. A part moves,
  senses *q*, and goes on with *p* or with *r*. Nothing after the observation needs *q* itself, and eq. 10 does not say
  that it is in *H*. If the move also makes *q* true where a hidden *c* holds, the part must not be reused where *c* can
  be true: *q* would then say nothing about *p*. The paper does not have this case, because no action of a simple
  problem does that.
* **A part is not reused where a fact in *H* is recorded as known** (Alg. 3, l. 6). This only saves time. With it,
  reused parts hardly ever observe what is already known, and most candidates are rejected without a question to the SAT
  solver. It costs a few matches: a part that observes a fact which does not matter is refused where that fact is known.

In an experiment with effects without conditions, where all variants give valid plans, leaving the observed fact out
unless a child needs its value made a difference on two of 85 problems: wumpus10 had 21 % fewer nodes and took 3.5 times
as long. Without any test of *H*, doors15 had 20 % fewer nodes, but wumpus10 was not finished after 25 minutes.

### Tried and dropped

* **Remembering the answers of reuse tests.** Only 5 % of the questions repeat, so it saved nothing.
* **Merging equal parts of the finished graph.** No two nodes of a doors plan have the same sub-plan, so there is
  nothing to merge.

### Why the graphs are larger than in the paper

CPOR Table 1 reports 514 nodes for doors15 and 1,726 for wumpus10; ours have about 1,020 and 11,300. The reason is only
partly known. In doors, 84 % of the nodes are moves between doors that the classical planner tries in an order that
depends on the seed, and the paper does not say how its planner breaks such ties. Another part is *H*: Alg. 4 as printed
leaves out the observed fact, which gives 831 nodes for doors15. On wumpus10 the printed loop comes closer, with about
6,300 nodes.

## Belief tracking

### Each belief keeps the regression of every fact

The papers keep the history and regress each question through all of it. Here a belief keeps, for every fact, the
formula over the initial state that says when it is true now. An action extends these formulas by one step, and a
question is a substitution. The answers are the same, by `regress(c, h·a) = regress(regress(c, a), h)`. A question takes
2 to 11 µs on average on the benchmark problems, against 14 to 18 ms in the earlier native planner, which encoded the
whole history again for every question.

### Actions may set and delete the same fact

Both papers assume that the effects of an action never contradict each other. PDDL and unified-planning allow it and say
that adding wins, so rejecting such actions would reject valid problems. For all other actions the equation is the
papers'.

### MiniSat instead of Z3

The earlier native planner linked to the library inside one version of the `z3-solver` package and broke with others.
MiniSat is small, has an MIT licence and is compiled into the package. The questions are small propositional problems
(30 to 160 µs each), for which Z3 has no advantage. Z3 is still used in the tests, as an independent judge.

### The solver is kept for the next question about the same belief

Whether a state is possible is asked many times about the same belief, above all by the reuse test. The SAT solver with
the clauses of the belief is kept between these questions. The clauses of a question hold only where a variable is true
that is made for it and that the search assumes, so they do not count for the next question.

* **Evidence.** wumpus10 takes 9 s instead of 20 s, and the time in the solver falls from 10 to 1.4 s. The problems that
  take 0.1 s or more take 10 to 20 % less time on average. Every plan is the same as with a new solver for every
  question, on all problems and seeds.
* **It is replaced** when earlier questions make up more than half of it. MiniSat has some work for every variable in
  every search, and it can keep the clauses of old questions: without a limit, 2,000 questions with 4,000 clauses each
  used 310 MB.
* **It is dropped** when another belief is made from this one by an observation, because the next questions are about
  that one. Otherwise a session with 2,000 observations of 4,000 facts used 878 MB instead of 58 MB.
* **Three examples are tried before the solver is asked.** A question whether a state is possible needs no search if a
  state that was found earlier satisfies it. With only the last state, as in the first version, there are sequences of
  questions that need a search every time, whether the solver is kept or not. Now the last three are kept and replaced
  in turn, and the search for each tries other values first: false for the first one, the opposite of the third one for
  the second, and its own values for the third, so it collects what the questions have in common. (While there is no
  third one yet, the last one that there is takes its place.) These are only preferences for the decisions of the
  solver, so the states need not be the closest ones.
  * On 11 kinds of sequences of 400 questions, among them some of the reuse test, each with 30 random numberings of the
    facts, one example and a new solver for every question needed 2 to 401 searches on average. The three examples need
    2 to 370: at most two more, and at most 28 % for 9 of the kinds.
  * On 27 groups of random beliefs and questions, one example needed 1.8 to 67 times as many searches.
  * On the benchmark problems the number of searches is almost the same, because most questions there have a negative
    answer, which no example can give.
  * Two examples are not enough. Always taking the opposite of the last one needed 232 searches instead of 2 where the
    questions ask for many facts to be false. Taking turns between false and the opposite needed 291 where they ask for
    the same mixture of values.
* **A question that the kept solver does not settle within 50 conflicts gets a new solver**, which tries false first and
  decides in its own order, as it was for every question before. The values that are tried first, or what the kept
  solver has learned to decide first, can lead into a hard part of the problem that a new solver avoids, such as one
  that assigns people to places, and only if certain facts hold. Without the limit, one question about such a belief
  took 2 s instead of 0.1 ms. The conflicts are counted before every decision only, so a search can exceed the limit. On
  the benchmark problems, none of 232,797 questions needed a new solver.
* **What is not guaranteed.** Which examples a belief has depends on the rule for choosing them. So a question can need
  a search that it did not need with another rule, and if the belief has a hard part, this search can take long. On four
  problems that were constructed to show this, with 1,800 random numberings of the facts in all, the first version with
  one example and new solvers ran into the time limit 4 times and this one 218 times. When every fact but one was
  replaced by its negation with probability 1/2, it was 327 and 300 times. So both rules have such cases, and which one
  is better depends on the encoding. A question with a negative answer changes no example. So if the preferred values
  lead into a hard part, each of several such questions in a row needs a new solver after its 50 conflicts: 50 of them
  took 19 ms instead of 11 ms.
* **Sampled worlds and witnesses** still get a new solver. Their search has a fixed order of decisions, which makes them
  unique, and they are few.

### Worlds are uniquely determined

A sampled world or a witness is not whatever model the solver finds first, but the one that agrees with a given list of
preferences as far as possible. So a plan depends on the seed and not on the version or the arithmetic of the solver.
The same plans were found on Linux and macOS.

## Translation to classical planning

### Knowledge is not a fact of the classical problem

*SDR §3.2* has facts for what is known, and merge actions that derive them when all worlds agree. Here an action
requires a literal in every sampled world directly, so plans have no steps for reasoning. A world that an observation
refutes satisfies every requirement from then on.

* **Why.** The merge actions make plans longer and the search deeper without adding anything.
* **Exactness.** The plans of the translation are exactly the action sequences that work in all sampled worlds that the
  observations do not refute. This was compared with a brute-force definition on more than 11 million small random
  problems without a mismatch. The guarantee needs both directions: a valid plan is never excluded, and a plan never
  fails in a world it was made for.

### Only facts that can differ between the worlds have copies

*SDR §3.2* has a copy of every fact for every world, and §3.3 leaves out those of a fact whose value is always known.
Here they are also left out if the sampled worlds agree on the fact and no action can change that. The tags of §3.2,
which would share a copy between some of the worlds, are not used here either.

* **Why.** The classical problems have the same plans and are smaller.
* **Evidence.** With the rule of §3.3, a classical problem of doors15 has twice as many facts and the solve takes 1.8 s
  instead of 0.9 s; with a copy of everything it takes 3.4 s. On average over the 85 problems it has 17 % more facts,
  and the numbers of calls and plan nodes are the same.

### Conditions with disjunctions

*SDR §2* and FF have only conjunctions of literals. *CPOR §2.1* and unified-planning allow any formula, and 11 of the 87
problems have a disjunction in a precondition or the goal after grounding. Four encodings were measured on real
problems.

* **A disjunction in a precondition or the goal** becomes a fact that every action keeps up to date. On a ViPlan problem
  with 8 worlds, FF then needs 15 to 20 ms per call, against 48 ms with helper actions per nesting level, 236 ms with
  helper actions per world, and 256 ms when the action is split.
* **A disjunction in the condition of an effect** is distributed into several effects while that stays small, and is
  otherwise evaluated by helper actions. On localize5 with 2 worlds that is 2.2 ms, against 74 ms with helpers per
  world.
* **What stays small** means at most 8 times the size of the original. Limits from 1 to unlimited were tried: below 8,
  localize5 needs helper actions and longer plans, and above 8 the problems grow without a gain. Without a limit, one
  artificial grid of 32 × 32 places grew to 4.1 million literals; with it, it has 21 thousand. None of the 87 problems
  needs helper actions, which would count as steps of the classical plan.

The chosen encoding is not the best everywhere. Some artificial problems were up to 1.8 times as fast with another one.

## Classical planners

### FF runs in a process of its own, one per call

FF v2.3 ends the process when something goes wrong and keeps state between searches: in the earlier native planner, five
captured searches gave plans that miss the goal when they ran after others. A new process for every call rules both out,
and a time or memory limit can end it at any moment. A typical call takes 0.8 to 2.4 ms, of which about 0.6 ms are for
starting a process.

### FF was changed

* **Its search is complete now.** FF dropped actions that only delete, and additions of facts that are already
  preconditions. Both can be necessary with conditional effects. The changed FF agrees with an exhaustive search on
  404,000 random problems.
* **Fixed limits are gone.** Its tables grow with the problem, and a failed allocation is reported.
* **The goal agenda is gone.** The earlier native planner did not use it either. Its effect on speed was not measured.

### Any classical planner of unified-planning

The two meta-engines pass the same classical problem to another planner. Nothing in them is specific to one.

* **One unary predicate over an object per fact** is the encoding. With one predicate without parameters per fact, Fast
  Downward needs 5 to 7 s per call on doors and blocks, with the unary predicate 0.3 to 0.7 s.
* **Conditional effects are removed by our own code** for planners without them. The compiler of unified-planning makes
  a variant for every subset of effects, also contradictory ones, on which one planner failed. Ours makes one for every
  set of conditions that can hold together. Tamer and Pyperplan solve eight of nine test domains with it, and four
  without it.
* **FF stays the default.** doors15 takes about 1 s with FF, 64 s with Tamer or Pyperplan, 117 s with Fast Downward and
  156 s with ENHSP, for about 165 calls each. They need 0.4 to 1 s for a call there, FF about 2 ms. On localize5, which
  has an action with 166 different conditions, only ENHSP finished within 15 minutes.

## What is supported and what is not

### Numbers, costs and noise

Three of the 37 capability probes are not solved: `p32_noisy_observe`, `p36_numeric` and `p37_action_costs`. No earlier
planner solves them either. unified-planning cannot read the first one, and the planner rejects the other two and names
the feature.

* **Noisy observations (p32)** state that a sensor is right with probability 0.8. unified-planning cannot read or
  represent this. And it is another kind of planning: both papers assume exact observations, and everything here removes
  the worlds that an observation contradicts. A noisy observation contradicts none, so the goal could hardly ever be
  *known* to hold. It needs probabilities and a goal such as "with 95 % certainty".
* **Numeric fluents (p36)**, here a tank of fuel. Every layer is propositional: what is known, the regression, the SAT
  solver, the translation and FF. Numbers would need a solver for arithmetic and another classical planner, and the
  guarantee would be lost, because the proof counts finitely many states. A bounded number can be written as levels:
  with the fuel as objects `f0` to `f10`, the same probe is solved.
* **Action costs (p37).** The planner looks for some plan and not for a cheap one, and FF v2.3 has no notion of cost.
  Accepting the metric would mean to ignore it silently. unified-planning also does not define what the cost of a
  branching plan is, such as the worst case or an average. This is the only one of the three that would be easy to
  accept: without the metric (`problem.clear_quality_metrics()`) the same probe is solved.

### Dead ends and problems without a solution

The planner does not prove that a problem has no solution, and does not search for a way around dead ends. It reports
`UNSOLVABLE_INCOMPLETELY` with the reason.

* **Why.** Neither paper has a method for it, and a general one is a search over beliefs, which the approach exists to
  avoid. The earlier native planner had such a search, with limits, and was still incomplete.
* **What it costs.** `medpks` and `medpks6` were solved by the earlier native planner and are not solved now. There a
  treatment can be given without knowing the illness, and a wrong one kills the patient. The planner checks that an
  action can be executed, not that it can be undone, and so it runs into the dead end.
* `UNSOLVABLE_PROVEN` is never returned. The C# planner returned it for problems that have solutions.

### One observed fluent per sensing action

A sensing action with several observed fluents, a compound observation or effects is rejected, although SDR §2 allows
several observed fluents and effects. unified-planning accepts such actions, but the earlier planners silently ignored a
part of them.

**How to split one.** In both papers an action observes the state *before* its effects. An action `a` that observes a
condition *o* becomes three actions, with a new fluent `saw` that is false initially:

* `a` as an ordinary action with its old preconditions and effects, the precondition `Not(saw)`, and an effect that
  makes `saw` true if *o* holds;
* `read`, a sensing action without preconditions that observes `saw`;
* `forget`, an ordinary action with the precondition `saw` that makes `saw` false.

If `a` observes several conditions, each gets a `saw`, a `read` and a `forget`.
[test_split_action.py](../tests/end_to_end/test_split_action.py) has a function that does all this. Whoever executes the
plan does `a` as before, answers `read` with what `a` observed last, and has nothing to do for `forget`.

* **Why nothing is lost.** The effects of an action read the state before it, so `saw` is what `a` observes. And a
  precondition has to be known, so `a` cannot be repeated before its last observation is.
* **Why not as in CPOR §2.1,** which first acts and then senses *o* itself. If the effects change *o*, that shows the
  wrong value.
* **Why `Not(saw)`.** Without it, a second `a` can overwrite an observation that nobody has read, which makes dead ends.
  In a corridor of three cells, in which each step reports a light and changes it, the planner then found no plan with
  any of 20 seeds; with it, it found a valid plan with all of them.
* **Measured** on 100,000 random problems with up to 16 initial states, by a search through all beliefs. The split
  problem had a plan, and dead ends, exactly when the original had. Without `Not(saw)`, 1,991 got dead ends that
  the original does not have. The split of CPOR §2.1 changed one or the other in 1,443 of the 50,000 problems in which
  every action observes at most one fluent.

**An observed negation** `Not(f)` is allowed, but plans and `update()` give the value of `f`, because unified-planning
speaks of observed fluents and its states have values for fluents only.

### Non-deterministic actions, and variants that prefer to sense

unified-planning cannot state non-deterministic effects, so CPOR's detection of cycles (Alg. 5) would have no use. The
variants SDR-Obs and SDR-SR are optional in the paper, and nothing measured here asked for them.

## Interface and robustness

* **Statuses.** Reaching a limit of time or memory has its own status, and no error is turned into "unsolvable". The
  earlier planners did that for several different causes.
* **A classical problem that a wrapped engine does not support** ends the solve with `UNSOLVABLE_INCOMPLETELY` and the
  engine's reason, not with `UNSUPPORTED_PROBLEM`. The given problem is supported, and which classical problems come up
  depends on the sampled worlds: over Fast Downward's `astar(lmcut())`, which has no conditional effects, doors5 with
  `sample_size=1` is solved for some seeds, and for others not, after 11 classical plans. unified-planning's own
  meta-engine for oversubscription has the same status for it.
* **Online errors are exceptions.** `get_action()` returns None only when the goal is known, because unified-planning's
  interface has no room for a status.
* **An online planner refuses a call while another one is running.** Overlapping calls have no meaning, and they could
  end the interpreter: an `asyncio` program that repeats a call after its timeout, while the first one still runs in its
  thread, crashed in 12 of 32 runs. A lock that waits was rejected, because the waiting time would escape the caller's
  time limit, and a call from a log handler would wait for ever.
* **Plan nodes visit shared parts once.** unified-planning's own printing and hashing unfold them. An earlier doors15
  plan with 607 nodes has 1.4 billion when unfolded.
* **Memory.** The planner answers `MEMOUT` instead of ending the process. It did so in all of 87,000 solves that ran
  out of memory under random limits, with Python 3.12. Rare cases remain at the very edge of a limit:
  * pybind11 can end the process if there is no memory to register an object that Python gets, which only a change of
    pybind11 can repair. The export therefore reads the plan graph as numbers. With an object for every node, 167 of
    81,000 exports that ran out of memory ended the process of a test build.
  * A following solve can answer `MEMOUT` again: after fewer than 1 of 150 solves that had some megabytes, and after 1
    of 18 that had less than one. Not all freed memory can be given back to the system, which may then have none left to
    start the classical planner.

## Dependencies and packaging

* **unified-planning** is pinned to a commit of its `master`. Its last release, 1.3.0, has no `ActionSelector`, the
  interface of the online planners. A package that depends on a commit cannot be on PyPI.
* **pybind11** is pinned to a commit after 3.1.0. That release crashes when Python has no memory for a new object, which
  [this change](https://github.com/pybind/pybind11/pull/6244) repairs.
* **GPL-3.0-or-later**, because FF is part of the package. A single licence for everything was preferred to an optional
  FF.
* **Python 3.11 or newer**, the versions that the pinned unified-planning supports. Windows is left out, because the
  helper process uses POSIX interfaces.
