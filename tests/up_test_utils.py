from contextlib import contextmanager
from functools import lru_cache

import unified_planning.environment as up_environment
from unified_planning.io import PDDLReader

from domains import domain_files

TEST_RANDOM_SEED = 0


@lru_cache(maxsize=None)
def _make_cached_test_environment(sdr: bool, cpor: bool, meta_cpor: bool):
    env = up_environment.Environment()
    env.credits_stream = None

    if sdr:
        env.factory.add_engine("SDRPlanning", "up_cpor.engine", "SDRImpl")
    if cpor:
        env.factory.add_engine("CPORPlanning", "up_cpor.engine", "CPORImpl")
    if meta_cpor:
        env.factory.add_meta_engine("MetaCPORPlanning", "up_cpor.engine", "CPORMetaEngineImpl")

    env._test_cache_key = (sdr, cpor, meta_cpor)
    return env


def make_test_environment(*, sdr: bool = False, cpor: bool = False, meta_cpor: bool = False):
    return _make_cached_test_environment(sdr, cpor, meta_cpor)


@lru_cache(maxsize=None)
def _parse_cached_test_problem(domain: str, sdr: bool, cpor: bool, meta_cpor: bool):
    env = _make_cached_test_environment(sdr, cpor, meta_cpor)
    return PDDLReader(env).parse_problem(*domain_files(domain))


def parse_test_problem(domain: str, env):
    cache_key = getattr(env, "_test_cache_key", None)
    if cache_key is None:
        return PDDLReader(env).parse_problem(*domain_files(domain))

    return _parse_cached_test_problem(domain, *cache_key).clone()


@contextmanager
def use_test_environment(env):
    previous_env = up_environment.GLOBAL_ENVIRONMENT
    up_environment.GLOBAL_ENVIRONMENT = env
    try:
        yield
    finally:
        up_environment.GLOBAL_ENVIRONMENT = previous_env
