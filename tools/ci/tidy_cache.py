"""Compile variants and their recorded header dependencies for a tidy cache unit."""
import os


def compile_variants(database):
    variants = {}
    for entry in database:
        source = os.path.realpath(os.path.join(entry['directory'], entry['file']))
        variants.setdefault(source, []).append(entry)
    return variants


def variant_headers(commands, dependencies, bdir):
    """A stable union requires a recorded dependency graph for every variant."""
    headers = set()
    for command in commands:
        output = command.get('output')
        obj = os.path.relpath(os.path.join(command['directory'], output), bdir) if output else None
        if obj not in dependencies:
            return None
        headers.update(dependencies[obj])
    return sorted(headers)
