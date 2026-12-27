// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "belief/belief.hpp"
#include "cpor/plan_graph.hpp"
#include "model/problem.hpp"
#include "oracles/bfs_planner.hpp"
#include "oracles/explicit_belief.hpp"
#include "sdr/online_planner.hpp"
#include "sdr/sampler.hpp"
#include "util/deadline.hpp"
#include "util/run.hpp"

namespace cpor {

/// A classical planner that gives the operators that stand for a fixed list of answers, one after another.
class ScriptedPlanner : public ClassicalPlanner {
 public:
  explicit ScriptedPlanner(std::vector<ClassicalResult> script) : script_(std::move(script)) {}
  ClassicalResult solve(const ClassicalTask&, Deadline&) override { return script_.at(calls++); }

  std::size_t calls = 0;

 private:
  std::vector<ClassicalResult> script_;
};

/// Counts the steps of a run instead of the time, so that a planner that goes on for ever fails soon. No test needs a
/// tenth of the steps.
Deadline step_limit();

/// The planners on top of the exact, slow components.
struct Setup {
  explicit Setup(std::shared_ptr<const Problem> pr, std::uint64_t seed = 0, int sample_size = 2,
                 std::shared_ptr<ClassicalPlanner> classical = std::make_shared<BfsPlanner>())
      : problem(std::move(pr)),
        run(std::make_shared<Run>(seed, Trace(), step_limit())),
        belief(std::make_shared<ExplicitBelief>(problem, 10000, run)),
        planner(problem, std::move(classical), std::make_shared<RandomSampler>(*problem), sample_size, run) {}

  std::shared_ptr<const Problem> problem;
  std::shared_ptr<Run> run;
  std::shared_ptr<ExplicitBelief> belief;
  OnlinePlanner planner;
};

/// The exact belief, in which every known literal is recorded, or the one of the planner, in which some are missing.
Belief::Ptr belief_of(const Setup& setup, bool exact);

/// Executes a plan in every initial world. Empty if it is valid, else what went wrong.
std::string first_flaw(const Problem& problem, const PlanGraph& graph);

}  // namespace cpor
