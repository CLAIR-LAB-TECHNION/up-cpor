// SPDX-License-Identifier: GPL-3.0-or-later
#include "sdr/online_planner.hpp"

#include <cstdint>
#include <new>
#include <utility>

#include "sdr/knowledge_translation.hpp"
#include "sdr/planning_failure.hpp"
#include "util/errors.hpp"

namespace cpor {

OnlinePlanner::OnlinePlanner(std::shared_ptr<const Problem> problem, std::shared_ptr<ClassicalPlanner> classical,
                             std::shared_ptr<const Sampler> sampler, int sample_size, std::shared_ptr<Run> run)
    : problem_(std::move(problem)),
      classical_(std::move(classical)),
      sampler_(std::move(sampler)),
      sample_size_(sample_size),
      run_(std::move(run)),
      form_(std::make_shared<ConjunctiveForm>(*problem_, run_->deadline)) {}

std::vector<int> OnlinePlanner::plan(Situation& situation) const {
  if (situation.sample.empty()) {
    const ScopedTimer timer(run_->metrics, "sampling");
    // Deviation: SDR §5.3.2 makes new random choices for every sample. Here every sample starts from a copy of the same
    // generator, so it prefers the same values. Similar branches then get similar plans, and more of them are reused.
    Rng rng = run_->rng;
    situation.sample = sampler_->sample(*situation.belief, sample_size_, rng);
  }
  const std::vector<World> worlds = situation.worlds();
  const KnowledgeTranslation translation = [&] {
    const ScopedTimer timer(run_->metrics, "translation");
    return KnowledgeTranslation(*form_, worlds, run_->deadline);
  }();
  const ClassicalResult result = [&] {
    const ScopedTimer timer(run_->metrics, "classical_planner");
    return classical_->solve(translation.task(), run_->deadline);
  }();
  switch (result.outcome) {
    case ClassicalResult::Outcome::Plan:
      break;
    case ClassicalResult::Outcome::Interrupted:
      throw Interrupted(result.reason);
    case ClassicalResult::Outcome::OutOfMemory:
      throw std::bad_alloc();
    default:
      throw PlanningFailure(result.outcome, result.reason);
  }
  std::vector<int> actions = translation.actions_of(result.plan);
  if (run_->trace.shows(TraceLevel::Plans)) {
    std::vector<std::string> names;
    names.reserve(actions.size());
    for (int action : actions) names.push_back(problem_->actions[action].name);
    run_->trace.emit(TraceLevel::Plans, "plan",
                     {{"worlds", static_cast<std::int64_t>(worlds.size())},
                      {"witnesses", static_cast<std::int64_t>(situation.witnesses.size())},
                      {"actions", std::move(names)}});
  }
  return actions;
}

bool OnlinePlanner::holds_or_add_witness(Situation& situation, Formula f, const std::string& reason,
                                         const std::string& of) const {
  if (!situation.add_witness(f)) return true;
  ++run_->metrics.counts[reason];
  run_->trace.emit(TraceLevel::Plans, reason,
                   {{"of", of}, {"witnesses", static_cast<std::int64_t>(situation.witnesses.size())}});
  return false;
}

bool OnlinePlanner::is_safe(Situation& situation, int action) const {
  const Action& a = problem_->actions[action];
  return holds_or_add_witness(situation, a.precondition, "precondition_witness", a.name);
}

bool OnlinePlanner::reaches_goal(Situation& situation) const {
  return holds_or_add_witness(situation, problem_->goal, "goal_witness", "the goal");
}

Situation start(Belief::Ptr initial) {
  if (!initial->consistent()) throw UnsupportedProblem("the constraints on the initial state contradict each other");
  return {std::move(initial), {}, {}};
}

}  // namespace cpor
