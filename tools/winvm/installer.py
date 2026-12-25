"""What the program that installs Contour has to know of Windows, and whether it does it: parts of
the experiment (experiment.py) after its first ten steps.
"""
import experiment
import infs

step, play = experiment.step, experiment.play


def _heard(its, name, installs):
    """Installs one after the other from `base`, each heard after a restart: the drops."""
    drops, out = [], None
    its._from_base(False)
    for number, (effect, how) in enumerate(installs, 1):
        its._install(f'{name}-{number}', effect, 'card', **how)
        out = its.start(f'{name}-{number}-play', play('soft'), step('report'), step('state'))
        drops.append(its._drop(out))
    return {'drops': drops, 'heard': experiment.verdict(drops[-1]), 'out': str(out)}


def vendor_alone(its, named):
    """A vendor's effect that its driver names by itself and not in a list, and then ours: as we
    install it beside a list, with the vendor's put into the lists by us, and with its own entry
    taken out too.
    """
    vendor = (infs.VENDOR, {'named': named})
    kind = named if named in infs.LISTS else 'efx'
    listed = {'first': ((kind, infs.VENDOR),)}
    return {words: _heard(its, f'{named}-{word}', [vendor, (infs.QUIETER, how)])
            for word, words, how in (
                ('plain', 'ours as it is', {}),
                ('listed', "the vendor's listed by us", listed),
                ('moved', 'and its own entry gone', {**listed, 'without': (named,)}))}


def loud(its):
    """What Windows' limiter makes of a loud bass without any effect, to compare Contour with."""
    its._from_base(False)
    return {f'loud bass at volume {level}': its.levels(
        its.start('plain-loud', play('bass', level=level)), experiment.BASS)
        for level in (1.0, 0.5)}


PARTS = {
    **{f'a vendor named alone, {named}': lambda its, named=named: vendor_alone(its, named)
       for named in infs.SINGLE},
    'loud bass without an effect': loud,
}


def run(its):
    for name, do in PARTS.items():
        its.part(name, lambda do=do: do(its))


def report(results):
    return '\n'.join(f'{name}: {results.get(name, "not run")}' for name in PARTS)
