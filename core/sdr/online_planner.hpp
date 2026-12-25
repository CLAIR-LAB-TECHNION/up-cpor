// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "classical/classical_planner.hpp"
#include "model/problem.hpp"
#include "sdr/conjunctive_form.hpp"
#include "sdr/sampler.hpp"
#include "sdr/situation.hpp"
#include "util/run.hpp"

namespace cpor {

/// Proposes the next actions in a situation: samples possible worlds, translates and calls the classical planner
/// (SDR Alg. 2 l.3-10). The plan reaches the goal in the sampled worlds; whether its actions are safe in every
/// possible world is for the caller to check.
class OnlinePlanner {
 public:
  /// `sample_size` is the number of worlds of a fresh sample, s' included. Witnesses come on top of them.
  OnlinePlanner(std::shared_ptr<const Problem> problem, std::shared_ptr<ClassicalPlanner> classical,
                std::shared_ptr<const Sampler> sampler, int sample_size, std::shared_ptr<Run> run);

  const Problem& problem() const { return *problem_; }
  Run& run() const { return *run_; }

  /// A sequence of actions, in which every sensing action is taken to show what it shows in s'. Fills the sample
  /// of the situation if it is empty. Throws PlanningFailure.
  std::vector<int> plan(Situation& situation) const;

  /// Whether the precondition of `action` is known to hold. If not, a world in which it fails joins the witnesses,
  /// so the next plan will not fail in the same way (SDR §5.1).
  bool is_safe(Situation& situation, int action) const;
  /// The same for the goal, at the end of a plan.
  bool reaches_goal(Situation& situation) const;

 private:
  bool holds_or_add_witness(Situation& situation, Formula f, const std::string& reason, const std::string& of) const;

  std::shared_ptr<const Problem> problem_;
  std::shared_ptr<ClassicalPlanner> classical_;
  std::shared_ptr<const Sampler> sampler_;
  int sample_size_;
  std::shared_ptr<Run> run_;
  std::shared_ptr<const ConjunctiveForm> form_;
};

/// The initial situation. Throws UnsupportedProblem if no initial state is possible.
Situation start(Belief::Ptr initial);

}  // namespace cpor
