from pathlib import Path

BENCHMARKS_DIR = Path(__file__).resolve().parent.parent / "benchmarks"

# Benchmark domains (benchmarks/problems/<name>/).
DOMAINS = (
    "blocks2",
    "blocks3",
    "blocks7",
    "colorballs2-2",
    "doors5",
    "doors15",
    "localize5",
    "unix1",
    "wumpus05",
)

# Benchmark domains not used by the meta-engine tests.
MORE_DOMAINS = ("doors7",)

# Small domains written to exercise specific features (benchmarks/extra/<name>/):
#   scan    a sensing action with an effect      bomb, bomb8   negative goals, conditional effects
#   lights  independent unknowns, an or-constraint, conditional effects on negated conditions
#   keys    two levels of uncertainty, typed objects, a disjunctive goal
#   grid    a localization corridor               medpks, medpks6  dead ends (forall effects in medpks6)
#   elog, elog3  logistics with sensing           rocks, rocks6    rocksample-style, disjunctive goals
#   unix9   nine directories to search
EXTRA_DOMAINS = (
    "scan", "bomb", "bomb8", "lights", "keys", "grid",
    "medpks", "medpks6", "elog", "elog3", "rocks", "rocks6",
    "unix9",
)


def domain_files(domain: str):
    """(domain file, problem file) of a benchmark or extra domain."""
    folder = BENCHMARKS_DIR / ("extra" if domain in EXTRA_DOMAINS else "problems") / domain
    return str(folder / "domain.pddl"), str(folder / "problem.pddl")
