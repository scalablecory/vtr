"""How many processors this process may use: under `taskset`, or in a container with a set of them,
fewer than the machine has (os.cpu_count). What runs several things at a time asks here, and so does
what says how long they take."""
import os


def usable():
    return len(os.sched_getaffinity(0))


def tidy_jobs(env=os.environ):
    """How many clang-tidy run at a time: VTR_TIDY_JOBS, else as many as a build has jobs, so that
    who gives a limit for builds has given it for the lint step too."""
    given = env.get('VTR_TIDY_JOBS', '')
    return int(given) if given.isdigit() and int(given) else build_jobs(env)


def build_jobs(env=os.environ):
    """What keeps a build busy: CMAKE_BUILD_PARALLEL_LEVEL, but no more than the processors, which
    ninja counts so too."""
    given = env.get('CMAKE_BUILD_PARALLEL_LEVEL', '')
    return min(int(given), usable()) if given.isdigit() and int(given) else usable()
