"""The installation files of the test effects, one set for each form that decision 0254 asks about.

    pack-efx, pack-mfx   an effect pack: for every output, whatever its driver
    card                 an extension of one sound card's driver, whose identifiers are read in
                         the machine first (`Card`)

An effect is a software component: its INF puts the DLL into the driver store and tells the
engine of it. A second INF, the extension, brings the component to a device: the pack to the
computer itself, the card's to the card.

The keys of a pack are named in Microsoft's header audioenginebaseapo.h; how an INF brings
them is not documented, and that a pack may have an endpoint effect neither: that is what the
experiment is for. The keys of the card's form are documented (Microsoft Learn, "Implementing
Audio Processing Objects").
"""
import dataclasses
import re

FX = '{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D}'
MODES = '{D3993A3F-99C2-4402-B5EC-A92A0367664B}'
NAME = '{B725F130-47EF-101A-A5F1-02608C9EEBAC},10'
SCHEMA = '{7ABF23D9-727E-4D0B-86A3-DD501D260001}'
ANY_OUTPUT = '{00000000-0000-0000-0000-000000000000}'
AUDIO_INTERFACES = '{6994AD04-93EF-11D0-A3CC-00A0C9223196}'  # KSCATEGORY_AUDIO
OBJECT_INTERFACE = '{FD7F2B29-24D0-4B5C-B177-592C39F9CA10}'  # IAudioProcessingObject
# default, communications, speech: what a mode effect of a pack takes
MODE_LIST = ('{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}', '{98951333-B9CD-48B1-A0A3-FF40682D73F7}',
             '{FC1CFC9B-B9D6-4CFA-B5E0-4BB2166878B2}')
TEXT, LIST, NUMBER, PATH = '0', '0x00010000', '0x00010001', '0x00020000'
LIST_APPEND = '0x00010008'
KEY_ONLY = '0x00000010'
STORES = ('Default', 'User', 'Volatile')
FORMS = ('pack-efx', 'pack-mfx', 'card')


@dataclasses.dataclass(frozen=True)
class Effect:
    """A DLL of `vtr_audio_effect`, and the names it is installed under."""
    dll: str
    id: str  # as in its `about`
    title: str
    word: str  # of the component's hardware identifier and the file names
    pack: str
    extension: str  # Windows tells extensions apart by this


QUIETER = Effect('quieter_effect.dll', '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A01}', 'Quieter by 6 dB',
                 'QUIETER', '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A11}',
                 '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A21}')
VENDOR = Effect('vendor_effect.dll', '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A02}', 'Vendor by 3 dB',
                'VENDOR', '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A12}',
                '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A22}')
CONTOUR = Effect('contour_effect.dll', '{3F1C7A52-9F0E-4B63-8A51-6D0C217E94B8}', 'Contour',
                 'CONTOUR', '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A13}',
                 '{5B0E6C0A-6D3F-4B0C-8E0D-3C1D7A7E5A23}')


@dataclasses.dataclass(frozen=True)
class Card:
    """A sound card as Windows names it. It comes out of the machine, so it is checked."""
    hardware: str
    interfaces: tuple

    def __post_init__(self):
        if not re.fullmatch(r'HDAUDIO\\FUNC_\w{2}&VEN_\w{4}&DEV_\w{4}(&SUBSYS_\w{8})?'
                            r'|USB\\VID_\w{4}&PID_\w{4}(&MI_\w{2})?', self.hardware):
            raise ValueError(f'not a sound card: {self.hardware!r}')
        if not self.interfaces:
            raise ValueError('a sound card without an interface')
        for name in self.interfaces:
            if not re.fullmatch(r'[A-Za-z0-9_]{1,60}', name):
                raise ValueError(f'not an interface: {name!r}')


def _head(kind, guid, catalogue, *more):
    return ['[Version]', 'Signature = "$WINDOWS NT$"', f'Class = {kind}', f'ClassGuid = {guid}',
            'Provider = %Maker%', 'DriverVer = 12/25/2026,0.1.0.0', f'CatalogFile = {catalogue}',
            'PnpLockDown = 1', *more, '', '[Manufacturer]',
            '%Maker% = Models,NTamd64.10.0...22000', '', '[Models.NTamd64.10.0...22000]']


def _tail(effect):
    return ['', '[Strings]', 'Maker = "vtr test"', f'Title = "{effect.title}"', '']


def _add(key, name, kind, *values):
    quoted = [value if kind == NUMBER else f'"{value}"' for value in values]
    return ','.join(['HKR', f'"{key}"', f'"{name}"' if name else '', kind, *quoted])


def component(effect, pack=None, outside=False):
    """The effect itself. `pack` is 'efx' or 'mfx' if it registers an effect pack too.

    `outside`: the DLL is not part of the package, so that no catalogue vouches for it. It is
    looked for in Program Files, in vtr-test."""
    lines = _head('AudioProcessingObject', '{5989FCE8-9CD0-467D-8A6A-5419E31529D4}',
                  f'{effect.word.lower()}.cat')
    lines += [f'%Title% = Effect,SWC\\VEN_VTR&AID_{effect.word}', '']
    if not outside:
        lines += ['[SourceDisksNames]', '1 = %Title%', '', '[SourceDisksFiles]',
                  f'{effect.dll} = 1', '', '[DestinationDirs]', 'Effect.Files = 13', '',
                  '[Effect.Files]', effect.dll, '']
    folder = '%16422%\\vtr-test' if outside else '%13%'
    lines += ['[Effect.NT]', *([] if outside else ['CopyFiles = Effect.Files']),
              'AddReg = Effect.Object' + (',Effect.Pack' if pack else ''), '',
              '[Effect.NT.Services]', 'AddService = ,2', '', '[Effect.Object]']
    class_key = f'Classes\\CLSID\\{effect.id}'
    engine_key = f'AudioEngine\\AudioProcessingObjects\\{effect.id}'
    lines += [_add(class_key, '', TEXT, effect.title),
              _add(class_key + '\\InProcServer32', '', PATH, f'{folder}\\{effect.dll}'),
              _add(class_key + '\\InProcServer32', 'ThreadingModel', TEXT, 'Both'),
              _add(engine_key, 'FriendlyName', TEXT, effect.title),
              _add(engine_key, 'Copyright', TEXT, 'vtr'),
              _add(engine_key, 'MajorVersion', NUMBER, '1'),
              _add(engine_key, 'MinorVersion', NUMBER, '0'),
              _add(engine_key, 'Flags', NUMBER, '0xF')]  # as the object says of itself
    lines += [_add(engine_key, name, NUMBER, '1') for name in
              ('MinInputConnections', 'MaxInputConnections', 'MinOutputConnections',
               'MaxOutputConnections', 'NumAPOInterfaces')]
    lines += [_add(engine_key, 'MaxInstances', NUMBER, '0xFFFFFFFF'),
              _add(engine_key, 'APOInterface0', TEXT, OBJECT_INTERFACE)]
    if pack:
        key = f'EffectPackRegistration\\{effect.pack}'
        # The number of an effect's place in the lists of keys; the list of its modes.
        single, composite, modes = {'mfx': (6, 14, 6), 'efx': (7, 15, 7)}[pack]
        lines += ['', '[Effect.Pack]',
                  _add(key, f'{FX},29', TEXT, SCHEMA), _add(key, NAME, TEXT, effect.title),
                  _add(key, f'{FX},26', TEXT, 'vtr test'), _add(key, f'{FX},24', NUMBER, '1'),
                  _add(key, f'{FX},25', NUMBER, '0')]
        key += '\\FxProperties'
        lines += [_add(key, f'{FX},32', NUMBER, '1'), _add(key, f'{FX},33', NUMBER, '0'),
                  _add(key, f'{FX},30', NUMBER, '1'), _add(key, f'{FX},31', NUMBER, '1'),
                  _add(key, f'{FX},23', LIST, '*'), _add(key, f'{FX},0', LIST, ANY_OUTPUT),
                  _add(key, f'{FX},{single}', TEXT, effect.id),
                  _add(key, f'{FX},{composite}', LIST, effect.id),
                  _add(key, f'{MODES},{modes}', LIST, *MODE_LIST)]
    return '\n'.join(lines + _tail(effect))


# How a card's driver names an effect: by itself, as an endpoint, a mode or a stream effect or in
# the two ways of Windows Vista ("pre-mix", "post-mix"), or in a list. The number is its place
# among the keys of effects; a list has one of its own, and so has the list of its modes.
SINGLE = {'efx': 7, 'mfx': 6, 'sfx': 5, 'postmix': 2, 'premix': 1}
LISTS = {'efx': (15, 7), 'mfx': (14, 6), 'sfx': (13, 5)}


def _named(effect, named, first):
    """The lines of a card's extension that name the effect. `first`, pairs of a kind of list and
    another effect: what is put into the lists before ours."""
    if named != 'list':
        lines = [_add('FX\\0', f'{FX},{SINGLE[named]}', TEXT, effect.id)]
        if named in LISTS:
            lines += [_add('FX\\0', f'{MODES},{LISTS[named][1]}', LIST_APPEND, *MODE_LIST)]
        return lines
    lines = []
    for kind, (number, modes) in LISTS.items():
        ids = [other.id for where, other in first if where == kind]
        if kind == 'efx':
            ids.append(effect.id)
        if ids:  # appended, so that the effects of others stay in the list
            lines += [_add('FX\\0', f'{FX},{number}', LIST_APPEND, *ids),
                      _add('FX\\0', f'{MODES},{modes}', LIST_APPEND, *MODE_LIST)]
    return lines


def extension(effect, card=None, named='list', first=(), without=()):
    """What brings the component to the computer, or with a `card` to that. `without`: ways in
    SINGLE whose entry is taken out of the card's keys."""
    lines = _head('Extension', '{E2F84CE7-8EFA-411C-AA69-97454CA4CB57}',
                  f'{effect.word.lower()}_ext.cat', f'ExtensionId = {effect.extension}')
    device = card.hardware if card else 'COMPUTER\\Generic'
    lines += [f'%Title% = Extension,{device}', '',
              '[Extension.NT]', '', '[Extension.NT.Components]',
              f'AddComponent = vtr_{effect.word.lower()},,Component', '',
              '[Component]', f'ComponentIDs = VEN_VTR&AID_{effect.word}']
    if card:
        lines += ['', '[Extension.NT.Interfaces]']
        lines += [f'AddInterface = {AUDIO_INTERFACES},"{name}",Output' for name in card.interfaces]
        lines += ['', '[Output]', 'AddReg = Output.Effects']
        if without:
            lines += ['DelReg = Output.Gone', '', '[Output.Gone]',
                      *(f'HKR,"FX\\0","{FX},{SINGLE[way]}"' for way in without)]
        lines += ['', '[Output.Effects]',
                  _add('FX\\0', f'{FX},0', TEXT, ANY_OUTPUT),
                  *_named(effect, named, first)]
        # Where the effect's settings are kept. Without these keys Windows opens no store for
        # them (0x80070490, "element not found"), neither to a program nor to the effect.
        context = f'FX\\0\\{effect.id}'
        lines += [_add(context, f'{FX},0', TEXT, ANY_OUTPUT)]
        lines += [f'HKR,"{context}\\{name}",,{KEY_ONLY}' for name in STORES]
    return '\n'.join(lines + _tail(effect))


def catalogue(name, files):
    """What `makecat` reads. The attribute says for which Windows the files are: 10 and later."""
    lines = ['[CatalogHeader]', f'Name={name}', 'ResultDir=.', 'CatalogVersion=2',
 'HashAlgorithms=SHA256', 'EncodingType=0x00010001',
             'CATATTR1=0x10010001:OSAttr:2:10.0', '', '[CatalogFiles]']
    for file in files:
        lines += [f'<HASH>{file}={file}', f'<HASH>{file}ATTR1=0x10010001:File:{file}']
    return '\n'.join(lines + [''])


def package(effect, form, card=None, outside=False, **how):
    """{file name: text} of all that a form needs beside the DLL. `how`: see `extension`."""
    word = effect.word.lower()
    if form == 'card':
        if card is None:
            raise ValueError('the form for a card needs the card')
        own, ext = component(effect, None, outside), extension(effect, card, **how)
    else:
        own, ext = component(effect, form.removeprefix('pack-'), outside), extension(effect)
    files = [f'{word}.inf'] if outside else [f'{word}.inf', effect.dll]
    return {f'{word}.inf': own, f'{word}_ext.inf': ext,
            f'{word}.cdf': catalogue(f'{word}.cat', files),
            f'{word}_ext.cdf': catalogue(f'{word}_ext.cat', [f'{word}_ext.inf'])}
