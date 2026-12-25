"""Command-line entry point: ``up-cpor-run domain_file problem_file output_file [online/offline]``.

Offline (default): solve with the CPOR planner and write the plan tree to
``output_file`` as a GraphViz DOT graph (``digraph contingent_plan``, the
format of the original C# planner's ``WritePlan``).

Online: run the SDR planner for 10 episodes against unified-planning's
simulated environment, printing each action and observation, and report how
many episodes reached the goal. ``output_file`` is not written in this mode.
"""
import sys

USAGE = "Usage: RunPlanner domain_file problem_file output_file [online/offline]"


def _action_label(action_instance) -> str:
    """``name~param1~param2``: an action instance as written in the DOT labels."""
    parts = [action_instance.action.name]
    parts.extend(str(p) for p in action_instance.actual_parameters)
    return "~".join(parts)


def write_plan_dot(root_node, output_file: str) -> None:
    """Write a ``ContingentPlanNode`` tree as a DOT graph.

    An invisible ``_nil`` node points at the root (node 0); every action is a
    node labelled ``<id>)<action>``; every sensing branch goes through a boxed
    ``true`` / ``false`` observation node. Shared subtrees are written once.
    """
    node_ids = {}
    node_labels = {}
    observation_nodes = {}
    edges = []
    next_id = [0]

    def alloc(node):
        node_ids[id(node)] = next_id[0]
        next_id[0] += 1
        return node_ids[id(node)]

    def visit(node):
        if node is None:
            return
        nid = node_ids.get(id(node))
        if nid is None:
            nid = alloc(node)
            action_instance = node.action_instance
            label = f"{nid}){_action_label(action_instance)}"
            node_labels[nid] = label

        if not node.children:
            return

        is_sensing = len(node.children) > 1
        if is_sensing:
            children_by_truth = {}
            for observation, child in node.children:
                truth = next(iter(observation.values())).is_true()
                children_by_truth[truth] = child

            for truth in (False, True):
                child = children_by_truth.get(truth)
                if child is None:
                    continue
                obs_id = next_id[0]
                next_id[0] += 1
                observation_nodes[obs_id] = truth
                edges.append((nid, obs_id))
                child_id = node_ids.get(id(child))
                if child_id is None:
                    child_id = alloc(child)
                    ai = child.action_instance if child.action_instance else None
                    if ai is not None:
                        node_labels[child_id] = f"{child_id}){_action_label(ai)}"
                    else:
                        node_labels[child_id] = f"{child_id}) Goal"
                    edges.append((obs_id, child_id))
                    visit(child)
                else:
                    edges.append((obs_id, child_id))
        else:
            _, child = node.children[0]
            child_id = node_ids.get(id(child))
            if child_id is None:
                child_id = alloc(child)
                ai = child.action_instance if child.action_instance else None
                if ai is not None:
                    node_labels[child_id] = f"{child_id}){_action_label(ai)}"
                else:
                    node_labels[child_id] = f"{child_id}) Goal"
                edges.append((nid, child_id))
                visit(child)
            else:
                edges.append((nid, child_id))

    if root_node is None:
        node_labels[0] = "0) Goal"
    else:
        visit(root_node)

    with open(output_file, "w") as f:
        f.write("digraph contingent_plan {\n")
        f.write('\t_nil [style="invis"];\n')
        for nid in sorted(node_labels):
            f.write(f'\t{nid} [label="{node_labels[nid]}"];\n')
        for obs_id, truth in sorted(observation_nodes.items()):
            f.write(f'\t{obs_id} [label="{str(truth).lower()}" ,shape="box"];\n')
        for src, dst in edges:
            f.write(f"\t{src} -> {dst};\n")
        f.write('\t_nil -> 0 [label=""];\n')
        f.write("}\n")


def _global_environment(engine_name: str, class_name: str):
    """unified-planning's global environment, with the engine registered.

    The global environment is used because unified-planning's PDDL reader
    cannot parse ``forall`` effects into a separately created ``Environment()``.
    """
    import unified_planning.environment as up_environment

    env = up_environment.get_environment()
    if engine_name not in env.factory.engines:
        env.factory.add_engine(engine_name, "up_cpor.engine", class_name)
    return env


def _run_offline(domain_file: str, problem_file: str, output_file: str) -> int:
    from unified_planning.io import PDDLReader
    from unified_planning.engines.results import PlanGenerationResultStatus

    env = _global_environment("CPORPlanning", "CPORImpl")
    reader = PDDLReader(env)
    problem = reader.parse_problem(domain_file, problem_file)

    with env.factory.OneshotPlanner(name="CPORPlanning") as planner:
        result = planner.solve(problem)

    if result.status != PlanGenerationResultStatus.SOLVED_SATISFICING:
        print(f"No plan found (status: {result.status}).")
        write_plan_dot(None, output_file)
        return 1

    write_plan_dot(result.plan.root_node, output_file)
    print(f"Plan written to {output_file}")
    return 0


def _run_online(domain_file: str, problem_file: str, output_file: str) -> int:
    from unified_planning.io import PDDLReader
    from unified_planning.model.contingent import SimulatedExecutionEnvironment

    env = _global_environment("SDRPlanning", "SDRImpl")
    reader = PDDLReader(env)
    problem = reader.parse_problem(domain_file, problem_file)

    CITERATIONS = 10
    successes = 0
    idx = 0
    for _ in range(CITERATIONS):
        sim = SimulatedExecutionEnvironment(problem)
        with env.factory.ActionSelector(name="SDRPlanning", problem=problem) as solver:
            print(f"Starting {problem.name}")
            while not sim.is_goal_reached():
                action = solver.get_action()
                if action is None:
                    print("*", end="")
                    break
                observation = sim.apply(action)
                solver.update(observation)
                print(f"{idx}) Executed {action}, received {observation}")
                idx += 1
        if sim.is_goal_reached():
            successes += 1
    print(f"{successes}/{CITERATIONS} episodes reached the goal.")
    return 0 if successes == CITERATIONS else 1


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) < 3:
        print(USAGE)
        return 0

    domain_file, problem_file, output_file = argv[0], argv[1], argv[2]
    online = len(argv) > 3 and argv[3] == "online"

    if online:
        return _run_online(domain_file, problem_file, output_file)
    return _run_offline(domain_file, problem_file, output_file)


if __name__ == "__main__":
    sys.exit(main())
