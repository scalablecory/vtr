"""What the program that installs Contour has to know of Windows, and whether it does it: parts of
the experiment (experiment.py) after its first ten steps.
"""
import experiment
import infs

step, play = experiment.step, experiment.play


def beside(its, named):
    """A vendor's effect that its driver names in some way, and then ours in the list: how much
    quieter the tone is with the first and with both, after a restart each.
    """
    word, drops, out = named.replace(' ', '-'), [], None
    its._from_base(False)
    for effect, how in ((infs.VENDOR, {'named': named}), (infs.QUIETER, {})):
        name = f'{word}-{effect.word.lower()}'
        its._install(name, effect, 'card', **how)
        out = its.start(f'{name}-play', play('soft'), step('report'), step('state'))
        drops.append(its._drop(out))
    vendor, both = drops
    return {'vendor': vendor, 'with ours': both, 'out': str(out),
            'both heard': None not in drops and vendor > 1 and abs(both - vendor - 6) < 0.5}


def loud(its):
    """What Windows' limiter makes of a loud bass without any effect, to compare Contour with."""
    its._from_base(False)
    return {f'loud bass at volume {level}': its.levels(
        its.start('plain-loud', play('bass', level=level)), experiment.BASS)
        for level in (1.0, 0.5)}


PARTS = {
    **{f'beside a vendor named as {named}': lambda its, named=named: beside(its, named)
       for named in (*infs.NAMED, 'every list')},
    'loud bass without an effect': loud,
}


def run(its):
    for name, do in PARTS.items():
        its.part(name, lambda do=do: do(its))


def report(results):
    return '\n'.join(f'{name}: {results.get(name, "not run")}' for name in PARTS)
