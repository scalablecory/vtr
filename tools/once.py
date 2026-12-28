"""An option that takes one value and is given two: argparse keeps the last and says nothing, so
`check.py test NAME -p linux-gcc -p linux-asan` tested on linux-asan alone, and a test that was
broken on linux-gcc was committed. `refuse_two(parser)` makes it a usage error, for every such
option of a parser and of its subcommands. An option made to be repeated (`append`) stays so, and
the same value twice is no mistake."""
import argparse


class Once(argparse._StoreAction):
    parsed = None  # the namespace that this option was last put into

    def __call__(self, parser, namespace, values, option_string=None):
        before = getattr(namespace, self.dest)
        if self.parsed is namespace and before != values:
            text = '%s then %s, and only one of them would count' % (
                shown(before), shown(values))
            # Its metavar says when it takes several: PRESET[,PRESET].
            if ',' in str(self.metavar) and isinstance(values, str):
                text += '; several go with commas: %s %s,%s' % (option_string, before, values)
            parser.error('%s is given twice: %s' % (option_string, text))
        self.parsed = namespace
        setattr(namespace, self.dest, values)


def shown(value):
    return ' '.join(map(str, value)) if isinstance(value, list) else str(value)


def refuse_two(parser):
    """The parser itself."""
    for action in parser._actions:
        if isinstance(action, argparse._SubParsersAction):
            for one in set(action.choices.values()):
                refuse_two(one)
        elif type(action) is argparse._StoreAction and action.option_strings:
            action.__class__ = Once
    return parser
