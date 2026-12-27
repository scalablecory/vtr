"""tools/winvm: the parts of the Windows experiment that need no machine. `winvm.py prove` and
`on_windows.py` have the rest, with QEMU and with this PC's Windows.
"""
import contextlib
import io
import json
from pathlib import Path
import re
import shutil
import socket
import struct
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'winvm'))
import answer  # noqa: E402
import disc  # noqa: E402
import experiment  # noqa: E402
import infs  # noqa: E402
import installer  # noqa: E402
import machine  # noqa: E402
import on_windows  # noqa: E402
import sound  # noqa: E402
import stick  # noqa: E402
import winvm  # noqa: E402

GIB = 1 << 30
CARD = infs.Card('HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012', ('eLineOutTopo',))
USB_CARD = 'USB\\VID_46F4&PID_0002&MI_00'


class InFolder(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.folder = Path(folder.name)
        # Nothing here starts QEMU, which this computer may not have.
        qemu = mock.patch.object(machine, 'qemu_binary', lambda name: f'/nowhere/{name}')
        qemu.start()
        self.addCleanup(qemu.stop)


class Sound(InFolder):
    def level(self, hertz, raw=None):
        path = self.folder / 'a.wav'
        if raw is not None:
            path.write_bytes(raw)
        return sound.levels(path, [hertz])[hertz]

    def tone(self, *how, **more):
        sound.tone(self.folder / 'a.wav', *how, **more)
        return (self.folder / 'a.wav').read_bytes()

    def test_a_tone_has_the_level_it_was_made_with(self):
        for db in (0, -12, -60):
            self.tone(1000, db, 1)
            for channel in self.level(1000):
                self.assertAlmostEqual(channel['db'], db, delta=0.05)
                self.assertGreater(channel['seconds'], 0.7)

    def test_another_pitch_is_not_the_tone(self):
        self.tone(1000, -12, 1)
        self.assertEqual(self.level(440), [None, None])

    def test_silence_around_the_tone_does_not_count(self):
        raw = self.tone(1000, -12, 1)
        quiet = bytes(48000 * 4)
        raw = raw[:40] + struct.pack('<I', 3 * len(quiet)) + quiet + raw[44:] + quiet
        self.assertAlmostEqual(self.level(1000, raw)[0]['db'], -12, delta=0.05)

    def test_what_a_limiter_adds_is_told(self):
        raw = bytearray(self.tone(1000, 0, 1))
        for at in range(44, len(raw), 2):
            value, = struct.unpack_from('<h', raw, at)
            struct.pack_into('<h', raw, at, max(-16000, min(16000, value)))
        self.assertGreater(self.level(1000, bytes(raw))[0]['rest_db'], -20)

    def test_a_tone_that_changes_has_two_ends(self):
        first = self.tone(1000, -7, 3)
        raw = first[:40] + bytes(4) + bytes(48000) + first[44:] + bytes(9600)
        (self.folder / 'b.wav').write_bytes(raw + self.tone(1000, -12, 3)[44:] + bytes(48000))
        for found, db in zip(sound.ends(self.folder / 'b.wav', 1000), (-7, -12), strict=True):
            self.assertAlmostEqual(found, db, delta=0.05)

    def test_a_struck_note_as_it_hits_and_as_it_rings(self):
        self.tone(50, -6, 3, struck=True)
        hits, rings = sound.strikes(self.folder / 'a.wav', 50)
        self.assertAlmostEqual(hits, -6.5, delta=0.1)
        self.assertAlmostEqual(rings, -22.1, delta=0.2)
        self.tone(50, -16, 3, struck=True)
        self.assertAlmostEqual(sound.strikes(self.folder / 'a.wav', 50)[0], hits - 10, delta=0.1)
        self.tone(1000, -80, 1)
        self.assertIsNone(sound.strikes(self.folder / 'a.wav', 50))

    def test_only_the_last_seconds_of_a_recording_count_if_so_asked(self):
        loud, soft = (self.tone(50, db, 3, struck=True) for db in (-6, -40))
        both = loud[44:] + soft[44:]
        path = self.folder / 'a.wav'
        path.write_bytes(loud[:40] + struct.pack('<I', len(both)) + both)
        self.assertAlmostEqual(sound.strikes(path, 50)[0], -6.5, delta=0.1)
        self.assertAlmostEqual(sound.strikes(path, 50, last=2.9)[0], -40.5, delta=0.3)

    def test_a_beat_has_one_level_wherever_the_seconds_begin(self):
        raw, path = self.tone(50, -6, 6, struck=True), self.folder / 'a.wav'
        for later in (0, 1440, 4320):  # frames
            path.write_bytes(raw[:44] + raw[44 + 4 * later:])
            for hits, rings in sound.course(path, 50, every=2.0, struck=True):
                self.assertAlmostEqual(hits, -6.5, delta=0.15)
                self.assertAlmostEqual(rings, -22.1, delta=0.3)

    def test_an_evening_has_a_voice_beats_and_a_pause(self):
        path = self.folder / 'a.wav'
        sound.evening(path, (1000, -12), (50, -3))
        rate, (left, right) = sound.read(path)
        self.assertEqual((rate, len(left)), (48000, 27 * 48000))
        course = sound.course(path, 1000, every=0.5)
        self.assertEqual(installer.parts_of(course), (-12.0, -12.0, -12.0))
        self.assertEqual([at for at, db in enumerate(course) if db is None], [*range(40, 46)])
        self.assertEqual([any(right[at * rate:(at + 1) * rate]) for at in range(27)],
                         [False] * 2 + [True] * 18 + [False] * 7)
        for at in (2, 2.5, 19.5):
            hit = right[int(at * rate):int((at + 0.02) * rate)]
            self.assertAlmostEqual(sound.decibels(max(hit)), -3.2, delta=0.1)

    def test_a_click_is_told_from_a_piece_that_was_lost(self):
        raw, frame = self.tone(60, -12, 3), 4
        self.assertEqual(sound.clicks(self.folder / 'a.wav'), [[], []])

        def heard(*parts):
            sounds = b''.join(parts)
            (self.folder / 'a.wav').write_bytes(raw[:40] + struct.pack('<I', len(sounds)) + sounds)
            return sound.clicks(self.folder / 'a.wav')
        cut = 44 + frame * 48200  # a quarter of a wave after a whole number of them
        self.assertEqual(heard(raw[44:cut], raw[44 + frame * 48000:]), [[1.004], []])
        self.assertEqual(heard(raw[44:cut], bytes(frame * 480), raw[cut + frame * 480:]),
                         [[], [1.004]])

    def test_each_channel_is_its_own(self):
        self.tone(600, -12, 1, channels=6, only=2)
        self.assertEqual([one is not None for one in self.level(600)],
                         [False, False, True, False, False, False])

    def test_a_recording_whose_size_was_never_written(self):
        raw = self.tone(1000, -12, 1)
        self.assertIsNotNone(self.level(1000, raw[:40] + bytes(4) + raw[44:])[0])

    def test_a_recording_that_was_cut_off(self):
        raw = self.tone(1000, -12, 1)
        self.assertIsNotNone(self.level(1000, raw[:len(raw) // 2 + 1])[0])

    def test_what_is_no_recording_is_refused(self):
        good = self.tone(1000, -12, 0.1)
        wrong = [b'', good[:20], b'RIFX' + good[4:], good[:36], good[:12] + good[36:]]
        for at, value in ((20, 3), (22, 0), (22, 9), (24, 1), (32, 6), (34, 24)):
            raw = bytearray(good)
            struct.pack_into('<H', raw, at, value)
            wrong.append(bytes(raw))
        for raw in wrong:
            with self.subTest(len(raw)), self.assertRaises(sound.NoSound):
                self.level(1000, raw)


class Answer(unittest.TestCase):
    def test_ours_has_nothing_but_documented_settings(self):
        self.assertEqual(answer.check(answer.text()), [])

    def test_what_the_owner_was_promised(self):
        text = answer.text()
        for words in ('<HideOnlineAccountScreens>true<', '<ProtectYourPC>3<', 'AllowTelemetry',
                      f'<ComputerName>{answer.COMPUTER}<', '/d 0 /f'):
            self.assertIn(words, text)

    def test_what_is_wrong_is_found(self):
        good = answer.text()
        for old, new, says in (
                ('<ProtectYourPC>3<', '<ProtectYourPC>4<', 'ProtectYourPC'),
                ('<AcceptEula>true</AcceptEula>', '<AcceptEulas>true</AcceptEulas>', 'documented'),
                ('pass="specialize"', 'pass="generalize"', 'generalize'),
                ('<FullName>tester</FullName>', '<FullName>a</FullName><FullName>b</FullName>',
                 'twice'),
                (' wcm:action="add"', '', 'wcm:action'),
                ('</unattend>', '', 'no XML'),
                ('unattend xmlns', 'attend xmlns', 'no XML')):
            with self.subTest(says):
                self.assertIn(old, good)
                self.assertIn(says, ' '.join(answer.check(good.replace(old, new))))


class Infs(unittest.TestCase):
    def test_the_ids_are_those_of_the_effects(self):
        folder = ROOT / 'examples/contour-windows'
        for effect, file in ((infs.QUIETER, 'machine/quieter_effect.cpp'),
                             (infs.VENDOR, 'machine/vendor_effect.cpp'),
                             (infs.CONTOUR, 'contour_effect.hpp')):
            found = re.search(r'\.id = "([^"]+)"', (folder / file).read_text())
            self.assertEqual('{%s}' % found[1].upper(), effect.id)

    def test_every_form_brings_its_component(self):
        for form in infs.FORMS:
            files = infs.package(infs.QUIETER, form, CARD)
            self.assertIn('SWC\\VEN_VTR&AID_QUIETER', files['quieter.inf'])
            self.assertIn('ComponentIDs = VEN_VTR&AID_QUIETER', files['quieter_ext.inf'])
            self.assertIn('<HASH>quieter_effect.dll', files['quieter.cdf'])

    def test_a_pack_is_for_the_computer_and_says_where_the_effect_is(self):
        for form, single in (('pack-efx', 7), ('pack-mfx', 6)):
            files = infs.package(infs.QUIETER, form)
            self.assertIn('COMPUTER\\Generic', files['quieter_ext.inf'])
            self.assertIn(f'"{infs.FX},{single}",0,"{infs.QUIETER.id}"', files['quieter.inf'])
            self.assertIn(f'"{infs.FX},{single + 8}",0x00010000,"{infs.QUIETER.id}"',
                          files['quieter.inf'])

    def test_the_card_keeps_what_others_have_in_the_list(self):
        files = infs.package(infs.QUIETER, 'card', CARD)
        self.assertNotIn('EffectPack', files['quieter.inf'])
        self.assertIn(CARD.hardware, files['quieter_ext.inf'])
        self.assertIn(f'"{infs.FX},15",0x00010008,"{infs.QUIETER.id}"', files['quieter_ext.inf'])
        for name in ('Default', 'User', 'Volatile'):  # or its settings have no place
            self.assertIn(f'HKR,"FX\\0\\{infs.QUIETER.id}\\{name}",,0x00000010\n',
                          files['quieter_ext.inf'])
        with self.assertRaises(ValueError):
            infs.package(infs.QUIETER, 'card')

    def test_an_effect_that_is_named_alone_is_in_no_list(self):
        for named, number in (('efx', 7), ('mfx', 6), ('sfx', 5), ('postmix', 2)):
            text = infs.package(infs.VENDOR, 'card', CARD, named=named)['vendor_ext.inf']
            self.assertIn(f'"{infs.FX},{number}",0,"{infs.VENDOR.id}"', text)
            for other in (13, 14, 15):
                self.assertNotIn(f'"{infs.FX},{other}"', text)

    def test_an_effect_in_every_list_has_the_modes_of_each(self):
        text = infs.package(infs.VENDOR, 'card', CARD, named='every list')['vendor_ext.inf']
        for number, modes in ((13, 5), (14, 6), (15, 7), (19, 11), (20, 12)):
            self.assertIn(f'"{infs.FX},{number}",0x00010008,"{infs.VENDOR.id}"\n', text)
            self.assertIn(f'"{infs.MODES},{modes}",0x00010008,', text)  # or it is for no sound

    def test_a_dll_outside_is_in_no_catalogue(self):
        files = infs.package(infs.QUIETER, 'pack-efx', None, True)
        self.assertNotIn('.dll', files['quieter.cdf'])
        self.assertNotIn('CopyFiles', files['quieter.inf'])
        self.assertIn('%16422%\\vtr-test\\quieter_effect.dll', files['quieter.inf'])

    def test_a_card_that_would_write_more_than_its_name_is_refused(self):
        for hardware, names in (('HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0012\n[x]', ('a',)),
                                ('PCI\\VEN_8086', ('a',)), (CARD.hardware, ()),
                                (CARD.hardware, ('a"\nAddReg = x',))):
            with self.subTest(hardware), self.assertRaises(ValueError):
                infs.Card(hardware, names)

    def test_a_line_that_windows_read_otherwise_is_found(self):
        text = 'HKR,"a","b,c",0,"d"\n'
        self.assertEqual(on_windows.misread(text, 'x||HKR|a|b,c|0|d\n'), [])
        self.assertEqual(on_windows.misread(text, 'x||HKR|a|b|c|0|d\n'), [text.strip()])


class Machine(InFolder):
    def test_it_stops_when_there_is_no_room(self):
        room = 10 * GIB, 60 * GIB
        machine.refuse_without_room('it', 10 * GIB, 60 * GIB, room)
        for used, free in ((10 * GIB + 1, 100 * GIB), (0, 60 * GIB - 1)):
            with self.assertRaises(machine.Stopped):
                machine.refuse_without_room('it', used, free, room)

    def test_both_places_are_looked_at(self):
        vm = machine.Machine(self.folder / 'home', self.folder / 'images')
        for full in ('home', 'images'):
            with mock.patch.object(machine, 'used_bytes', lambda at, full=full:
                                   100 * GIB if Path(at).name == full else 0), \
                    mock.patch.object(machine.shutil, 'disk_usage',
                                      lambda at: mock.Mock(free=900 * GIB)), \
                    self.assertRaises(machine.Stopped):
                vm.check_room()

    def test_a_hole_takes_no_room(self):
        with open(self.folder / 'sparse', 'wb') as file:
            file.truncate(GIB)
        (self.folder / 'full').write_bytes(b'x' * 100000)
        self.assertTrue(100000 <= machine.used_bytes(self.folder) < 1000000)

    def test_no_network_no_window_and_secure_firmware(self):
        vm = machine.Machine(self.folder, self.folder)
        for how in ({}, {'iso': 'a.iso'}, {'sound_as': 'usb'}):
            line = vm.command(self.folder / 'run', **how)
            self.assertEqual(line[line.index('-nic') + 1], 'none')
            self.assertEqual(line[line.index('-display') + 1], 'none')
            self.assertNotIn('-netdev', line)
            self.assertIn('smm=on', line[line.index('-machine') + 1])
            self.assertIn('driver=cfi.pflash01,property=secure,value=on', line)
        self.assertNotIn('bootindex=2', ' '.join(vm.command(self.folder)))

    def test_delete_leaves_what_is_not_the_machines(self):
        images = self.folder / 'images'
        images.mkdir()
        vm = machine.Machine(self.folder, images)
        for path in (vm.disk, vm.vars, images / 'other.iso', self.folder / 'other'):
            path.write_text('x')
        vm.runs.mkdir()
        vm.delete()
        self.assertEqual(sorted(path.name for path in self.folder.rglob('*')),
                         ['images', 'other', 'other.iso'])

    def test_one_user_at_a_time(self):
        with machine.Machine(self.folder, self.folder).alone(), \
                self.assertRaises(machine.Stopped), \
                machine.Machine(self.folder, self.folder).alone():
            pass

    def test_qemu_is_asked_past_its_events(self):
        path = self.folder / 'qmp'
        server = socket.socket(socket.AF_UNIX)
        self.addCleanup(server.close)
        server.bind(str(path))
        server.listen()

        def serve():
            peer, _ = server.accept()
            with peer, peer.makefile('rb') as lines:
                peer.sendall(b'{"QMP": {}}\n')
                for line in lines:
                    asked = json.loads(line)['execute']
                    peer.sendall(b'{"event": "RESUME"}\n' + (
                        b'{"error": {"desc": "no such thing"}}\n' if asked == 'wrong'
                        else b'{"return": {"a": 1}}\n'))
        thread = threading.Thread(target=serve)
        thread.start()
        qmp = machine.Qmp(path)
        self.assertEqual(qmp.ask('query-status'), {'a': 1})
        with self.assertRaisesRegex(machine.Stopped, 'no such thing'):
            qmp.ask('wrong')
        qmp.close()
        thread.join()


@unittest.skipUnless(stick.available(), 'no mtools')
class Stick(InFolder):
    def setUp(self):
        super().setUp()
        (self.folder / 'in/guest').mkdir(parents=True)
        (self.folder / 'in/guest/job.ps1').write_text('job')
        self.image = self.folder / 'stick.img'
        with mock.patch.object(stick, 'BYTES', 64 << 20):
            stick.make(self.image, self.folder / 'in')

    def put(self, name, data):
        (self.folder / 'file').write_bytes(data)
        stick._mtools('mcopy', '-i', self.image, self.folder / 'file', f'::/out/{name}')

    def test_files_go_in_and_results_come_out(self):
        self.assertEqual(stick._mtools('mtype', '-i', self.image, '::/guest/job.ps1'), 'job')
        self.assertEqual(stick.results(self.image, self.folder / 'none'), [])
        self.put('state-a.reg', b'results')
        self.assertEqual(stick.results(self.image, self.folder / 'out'), ['state-a.reg'])
        self.assertEqual((self.folder / 'out/state-a.reg').read_bytes(), b'results')

    def test_a_strange_name_is_refused(self):
        self.put('a b;c', b'')
        with self.assertRaises(stick.Unreadable):
            stick.results(self.image, self.folder / 'out')

    def test_too_much_is_refused(self):
        self.put('big', bytes(300000))
        with mock.patch.object(stick, 'MOST_OUT', 200000), self.assertRaises(stick.Unreadable):
            stick.results(self.image, self.folder / 'out')


class FakeWindows(experiment.Experiment):
    """An experiment whose starts are a small model of Windows: what is installed, and how
    loud it plays. `takes(form, test_mode)` is whether it runs an effect of that form."""

    def __init__(self, vm, takes, keeps=False):
        super().__init__(vm, None, say=lambda line: None)
        self.takes, self.keeps, self.starts = takes, keeps, []
        self.installed, self.test_mode = {}, False
        vm.restore.side_effect = self._restored

    def _restored(self, name):
        self.starts.append(f'restore {name}')
        self.installed, self.test_mode = {}, False

    def _packages(self, effect, form, outside=False, **how):
        return {effect: how or form}

    def start(self, name, *steps, packages=None, iso=None, sound_as='card', keys=()):
        self.starts.append(name)
        out = self.vm.home / f'{len(self.starts)}/out'
        out.mkdir(parents=True)
        for one in steps:
            word = one.get('effect')
            if one['do'] == 'test_mode':
                self.test_mode = True
            elif one['do'] == 'install':
                (effect, form), = packages.items()
                self.installed[word] = self.takes(form, self.test_mode)
            elif one['do'] == 'remove' and not self.keeps:
                del self.installed[word]
            elif one['do'] == 'card':
                names = [CARD.hardware + '&REV_1001', CARD.hardware] if sound_as == 'card' else [
                    'USB\\VID_46F4&PID_0002&REV_0000&MI_00', USB_CARD]
                (out / 'card.json').write_text(json.dumps(
                    [{'hardware': names, 'interfaces': list(CARD.interfaces)}]))
            elif one['do'] == 'state':
                (out / 'state-oem.txt').write_text('\n'.join(['own', *self.installed]))
                # Windows makes the output anew when something comes to its card.
                self.output = f'{{{len(self.starts):08x}-0000-0000-0000-000000000000}}'
                (out / 'state-devices.txt').write_text(
                    f'AudioEndpoint OK SWD\\MMDEVAPI\\{{0.0.0.00000000}}.{self.output} Speakers')
                (out / 'state-audio.reg').write_text(f'[HKEY]\n"clock"="{len(self.starts)}"\n')
            elif one['do'] in ('as_user', 'play'):
                (out / 'as-user.txt').write_text('said')
                (out / 'volume.txt').write_text(
                    f'level 1 db 0 by-card 1 channels {8 if "8" in sound_as else 2}')
            elif one['do'] == 'report':
                heard = any(self.installed.values())
                (out / 'modules.txt').write_text('> tasklist.exe\nImage Name\n' + (
                    'audiodg.exe  2552 quieter_effect.dll\n' if heard else 'INFO: none\n'))
        down = {'quieter': 6, 'vendor': 3}
        db = -12 - sum(down.get(word, 0) for word, heard in self.installed.items() if heard)
        self.loud = getattr(self, 'loud', {})
        self.loud[out] = db
        return out

    def levels(self, out, hertz):
        return [{'db': self.loud[out]}] * 2


class FakeInstaller(FakeWindows):
    """Windows with a small contour.exe: a step may be told to do its part badly."""

    def __init__(self, vm, bad=()):
        super().__init__(vm, lambda form, test_mode: True)
        self.bad, self.there, self.refuses, self.said = bad, 'nothing', False, {}
        self.results = {'base': {'out': str(self.folder(vm)), 'control': str(self.folder(vm)),
                                 'soft': -12, 'soft bass': [{'db': -12.0}]}}
        self.starts.clear()

    @staticmethod
    def folder(vm):
        out = vm.home / f'base-{len(list(vm.home.iterdir()))}'
        out.mkdir()
        (out / 'state-oem.txt').write_text('own')
        return out

    def _restored(self, name):
        super()._restored(name)
        self.there, self.refuses, self.maker = 'nothing', False, False
        self.turned, self.moves = (0.6, 0), 'still'  # bass and treble, and movement
        self.level_is = 'steady'

    def _run(self, program, words):
        """The status of a command, after which `there` is what is there."""
        verb = words.split()[0]
        if program == 'cut_off':
            self.there = 'something'
            return 9
        if verb == 'install':
            if self.refuses or self.there == 'whole':
                return 1
            self.there = 'half' if 'install' in self.bad else 'whole'
        elif verb == 'remove':
            self.there = 'something' if 'remove' in self.bad else 'nothing'
        elif verb == 'status' and self.away:
            return 1
        return 0

    def _remains(self):
        there, whole = self.there != 'nothing', self.there == 'whole'
        self.asked = getattr(self, 'asked', 0) + 1
        # The maker's certificate has a key, and ours leaves one if it is not deleted.
        keys = int(self.maker) + int('keys' in self.bad and there)
        return {'certificates': {'Root': int(self.there == 'something'), 'My': 0}, 'keys': keys,
                'packages': 2 * there, 'folders': ['Contour'] * there,
                'files': ['Contour.exe'] * there, 'key': there, 'listed': there,
                'journal': ('whole ' if whole else 'begun ') + '1 loud card' if there else '',
                'components': int(there), 'cards': int(there), 'outputs': [],
                'settings': 0 if 'no settings' in self.bad else
                2 * (self.turned != (0.6, 0) and (there or 'settings' in self.bad)),
                'volume': f'level {self.asked if "volume" in self.bad else 1}'}

    def start(self, name, *steps, on=None, within=0, whole=True, **how):
        out = super().start(name, *steps, **how)
        self.away, before, lines, found = False, self.there, [], []
        for one in steps:
            if one['do'] == 'install' and one['effect'] == 'vendor':
                (form,) = how['packages'].values()
                self.refuses, self.maker = form['named'] in ('efx', 'postmix'), True
            for words in one.get('commands', []) if one['do'] in (
                    'contour', 'while_it_plays') else []:
                said = 'said'
                if words == 'status' and self.there == 'nothing':
                    may = not self.refuses or 'status' in self.bad
                    said = f'Contour {"can" if may else "cannot"} be added here.'
                elif words == 'status':
                    said = 'said, bass {}, treble {}, '.format(*self.turned)
                    said += installer.MOVED[self.moves][0]
                    said += ', level loud: yes' * (self.level_is == 'loud')
                elif words.startswith('level') and 'steady' not in self.bad:
                    self.level_is = words.split()[1]
                elif words.startswith('movement') and 'unmoved' not in self.bad:
                    self.moves = words.split()[1]
                elif words == 'help':
                    said = 'other' if 'help' in self.bad else installer.HELP.read_text().strip()
                elif words.startswith(('bass', 'treble')) and 'deaf' not in self.bad:
                    knob, at = words.split()
                    self.turned = (float(at), 0) if knob == 'bass' else (self.turned[0], float(at))
                    self.turned = tuple(int(x) if x == int(x) else x for x in self.turned)
                lines.append(f'> {words}\n= {self._run("contour", words)}\n{said}\n')
            if one['do'] == 'cut_off':
                lines.append(f'> {one["words"]}\n= {self._run("cut_off", one["words"])}\n')
            elif one['do'] == 'remains':
                found.append(self._remains())
            elif one['do'] == 'say':
                on[one['words']](mock.Mock())
                self.away = 'out' in one['words']
            elif one['do'] == 'as_user':
                on[one['asks']](mock.MagicMock())
                if one['asks'] == 'yes':
                    self._run('contour', one['commands'][0])
            elif one['do'] == 'uninstall_entry':
                on['the entry asks'](mock.MagicMock())
                self._run('contour', 'remove')
            elif one['do'] == 'planted':
                (out / 'planted.txt').write_text('a.exe x.dll\n' if 'plants' in self.bad else '')
                (out / 'control.txt').write_text(
                    'victim.exe user a.dll\n' * ('no plant' not in self.bad)
                    + 'powershell.exe user b.dll')
                (out / 'as-user.txt').write_text('' if 'no plant' in self.bad else
                                                 'COR_PROFILER_PATH=b.dll')
            elif one['do'] == 'play_long':
                (out / 'engine.txt').write_text('now memory 5000 handles 1\n' * 8)
                (out.parent / 'sound.wav').write_text('')
            elif one['do'] == 'service' and 'service' in self.bad:
                self.moves = 'still'
            elif one['do'] == 'sleep':
                (out / 'sleep.txt').write_text('none')
        (out / 'contour.txt').write_text(''.join(lines))
        (out / 'remains.txt').write_text(''.join(json.dumps(one) + '\n' for one in found))
        if any(one['do'] == 'state' for one in steps):
            (out / 'state-oem.txt').write_text('own' if self.there == 'nothing' else 'own\nours')
            for name in ('state-devices.txt', 'state-audio.reg'):
                (out / name).unlink()
        # Where a start both plays and changes something, the sound is before the change.
        self.heard = getattr(self, 'heard', {})
        self.heard[out] = (before if steps[0]['do'] == 'play' else self.there) == 'whole'
        self.stood = {**getattr(self, 'stood', {}), out: (self.turned, self.moves)}
        return out

    def _is_heard(self, out):
        return self.heard[out] and 'silent' not in self.bad

    def strikes(self, path, hertz, last=None):
        """A note as it hits and as it rings."""
        if hertz != installer.BEAT or 'no beat' in self.bad:
            return None
        less = installer.MOVED[self.stood[path.parent / 'out'][1]][1:3]
        return [-6.5 - less[0], -22.0 - less[1]] if self._is_heard(path.parent / 'out') else [
            -6.5, -22.0]

    def clicks(self, path):
        """One where the tone begins, and gaps of a busy host."""
        clicks = 'click' in self.bad and self._is_heard(path.parent / 'out')
        return [[1.0, 20.0] if clicks else [1.0], [5.0]]

    def levels(self, out, hertz):
        turned, moves = self.stood[out]
        less = installer.CURVES[turned][hertz]
        if moves != 'still' and hertz == installer.SOFT:
            less = installer.MOVED[moves][3]
        if not self._is_heard(out):
            less = 0
        if 'no treble' in self.bad and hertz == 10000:
            return [None] * 2
        return [{'db': self.loud[out] - less}] * 2

    def level(self, path):
        """What is heard of the parts of 'its loud level', or None for another start."""
        name = self.starts[int(path.parent.name) - 1]
        if name == 'level-loud':
            down = (3, 8.7, 8.7 if 'stays' in self.bad else 3)
            if 'silent' in self.bad:
                down = (0, 0, 0)
            return [None, *[-12.0] * 2, None, *[-12.0 - down[0]] * 4, -17.0, *[
                -12.0 - down[1]] * 4, None, *[-12.0 - down[2]] * 7]
        if name == 'level-turned':
            again = [] if 'stays' in self.bad else [-15.0] * 5
            return [None, *[-15.0] * 9, *[-20.6] * 5, *again]
        return None


class Installer(InFolder):
    # The seconds of a tone with Contour coming, off, on, moving, still and going, some mixed.
    TURNED = (None, -12.0, -12.0, None, -20.6, -20.6, -16.2, -12.0, -12.0, -20.6, -20.6, -25.1,
              -30.6, -30.6, -24.0, -20.6, -20.6, None, -12.0, -12.0, -12.0)

    def run_with(self, *bad, course=None, turned=TURNED):
        home = self.folder / f'run-{len(list(self.folder.iterdir()))}'
        home.mkdir()
        fake = FakeInstaller(mock.Mock(home=home), bad)
        with mock.patch.object(sound, 'course', lambda path, hertz, every=1.0, struck=False: list(
                               course or [None, *[[-7.0, -20.0]] * 8, None]) if struck else
                               fake.level(path) or list(turned)), \
                mock.patch.multiple(sound, strikes=fake.strikes, clicks=fake.clicks), \
                mock.patch.object(installer.time, 'sleep'):
            installer.run(fake)
        return fake

    def wrong(self, fake):
        return {name.removeprefix('contour.exe: '): found['wrong']
                for name, found in fake.results.items() if found.get('wrong')}

    def test_an_installer_that_does_all_of_it(self):
        fake = self.run_with()
        self.assertEqual(self.wrong(fake), {})
        self.assertEqual(sorted(fake.results), sorted([*installer.PARTS, 'base']))
        self.assertEqual(fake.results['contour.exe: installed and removed']['bass down'], 0.4)
        self.assertEqual(fake.results['contour.exe: installed and removed']['soft down'], 8.6)
        self.assertEqual(fake.results['contour.exe: installed and removed']['left_count'], 0)
        self.assertEqual(fake.results["contour.exe: beside a maker's effect"]['mfx'],
                         {'maker': 3.0, 'said': 'said', 'both': 11.6, 'after': 3.0})
        self.assertIn('sleep: ', installer.report(fake.results))

    def test_a_movement_that_is_not_what_was_asked_for(self):
        found = self.run_with().results['contour.exe: its movement']
        self.assertEqual(found['hits'], ([5.29, 8.73], 19.5))
        self.assertEqual(found['a program turned down low']['plain'], [-6.5, -22.0])
        part = 'its movement'
        wrong = self.wrong(self.run_with('unmoved'))
        self.assertEqual(len([one for one in wrong[part] if 'status says' in one]), 6)
        self.assertIn('hits: ([0.75, 1.21], 12.0) dB down, not [5.29, 8.73, 19.5]', wrong[part])
        wrong = self.wrong(self.run_with('service'))
        self.assertEqual(sorted(wrong), [part])
        self.assertEqual(len(wrong[part]), 2)
        self.assertTrue(all(one.startswith("after a restart of Windows' sound: ")
                            for one in wrong[part]))
        self.assertEqual(self.wrong(self.run_with('no beat'))[part], ['the beat is not heard'])
        self.assertIn('hits: ([0.0, 0.0], 0) dB down, not [5.29, 8.73, 19.5]',
                      self.wrong(self.run_with('silent'))[part])
        (click,) = self.wrong(self.run_with('click'))[part]
        self.assertEqual(click, 'clicks while the knob was turned: [1.0, 20.0], and without: [1.0]')

    def test_a_loud_level_that_is_not_what_was_asked_for(self):
        part = 'its loud level'
        found = self.run_with().results['contour.exe: ' + part]
        self.assertEqual(found['the voice'], (3.0, 8.7, 3.0))
        self.assertEqual(found['while it was turned'], [-15, -21, -15])
        self.assertEqual(self.wrong(self.run_with('steady')), {part: [
            'status says said, bass 0.8, treble 0, movement 0 (still)\n']})
        self.assertEqual(self.wrong(self.run_with('stays')), {part: [
            'the voice is (3.0, 8.7, 8.7) dB down, not (3.0, 8.7, 3.0)',
            'heard while it was turned: [-15, -21]']})
        self.assertIn('the voice is (0.0, 0.0, 0.0) dB down, not (3.0, 8.7, 3.0)',
                      self.wrong(self.run_with('silent'))[part])

    def test_a_course_without_its_pause_has_no_parts(self):
        self.assertIsNone(installer.parts_of([None, *[3.0] * 20, None]))
        self.assertIsNone(installer.parts_of([3.0] * 20 + [None] + [3.0] * 5))
        self.assertIsNone(installer.parts_of([None] * 9))
        self.assertEqual(installer.parts_of([1.0, 2.0, 3.0, 4.0, 5.0, 6.0, None, None, 7.0, 8.0,
                                             9.0, 10.0, 11.0, 12.0]), (3.0, 4.0, 9.0))

    def test_a_removal_that_leaves_something(self):
        wrong = self.wrong(self.run_with('remove'))
        self.assertEqual(sorted(wrong), sorted([
            'installed and removed', 'cut off', 'the power goes', 'the card begins anew',
            'the card is taken out', 'other cards', "beside a maker's effect", 'without rights',
            'while it plays', 'its movement', 'its loud level']))
        for text in ('certificate in Root', 'packages: 2', "folders: ['Contour']", 'key: True',
                     'listed: True', 'components: 1', 'cards: 1', 'journal: begun 1 loud card'):
            self.assertIn('killed at journal: ' + text, wrong['cut off'])
        self.assertIn('removal killed at journal: key: True', wrong['cut off'])

    def test_an_installation_that_does_not_come_to_its_end(self):
        wrong = self.wrong(self.run_with('install'))
        for name in ('installed and removed', 'cut off', 'the card begins anew', 'other cards',
                     "beside a maker's effect", 'without rights', 'planted files', 'an hour'):
            self.assertIn('journal: begun 1 loud card', ' '.join(wrong[name]), name)

    def test_curves_that_are_not_those_of_the_knobs(self):
        self.assertEqual(self.run_with().results['contour.exe: its curves']['bass 1, treble 1'],
                         {30: 0.2, 60: 2.8, 1000: 14.7, 10000: 6.7})
        shutil.rmtree(self.folder)
        self.folder.mkdir()
        wrong = self.wrong(self.run_with('silent'))['its curves']
        self.assertIn('bass 0.8, treble 0: 1000 Hz is 0 dB down, not 12.0', wrong)
        self.assertIn('bass 1, treble 0: 60 Hz is 0 dB down, not 2.8', wrong)

    def test_knobs_that_do_not_turn(self):
        wrong = self.wrong(self.run_with('deaf'))
        self.assertEqual(list(wrong), ['installed and removed', 'its curves', 'its movement',
                                       'the card is taken out'])
        self.assertIn('bass 1, treble 1: status says said, bass 0.6, treble 0, movement 0 (still)'
                      '\n', wrong['its curves'])
        self.assertIn('bass 1, treble 1: 10000 Hz is 8.9 dB down, not 6.7', wrong['its curves'])

    def test_a_pitch_that_is_not_there(self):
        wrong = self.wrong(self.run_with('no treble'))
        self.assertEqual(wrong, {'its curves': [
            f'bass {bass}, treble {treble}: 10000 Hz is None dB down, not {want[10000]}'
            for (bass, treble), want in installer.CURVES.items()]})

    def test_settings_that_stay_after_the_removal(self):
        self.assertEqual(self.wrong(self.run_with('settings')), {
            'installed and removed': ['settings: 2'] * 2, 'its movement': ['settings: 2'],
            'the card is taken out': ['settings: 2']})

    def test_settings_that_were_never_seen_prove_nothing(self):
        self.assertEqual(self.wrong(self.run_with('no settings')), {
            name: ['no setting is stored where it is looked for']
            for name in ('installed and removed', 'the card is taken out')})

    def test_a_help_that_is_not_the_one_in_the_file(self):
        self.assertEqual(self.wrong(self.run_with('help')), {
            'installed and removed': ['the help is not contour_help.out']})

    def test_an_effect_that_nobody_hears(self):
        wrong = self.wrong(self.run_with('silent'))
        self.assertEqual(wrong['installed and removed'], [
            'the bass is 0.00 dB down, and the rest 0 dB'])
        self.assertIn('restart: not heard', wrong['the card begins anew'])
        self.assertIn('not heard when the card is back', wrong['the card is taken out'])
        self.assertEqual(len(wrong["beside a maker's effect"]), 4)

    def test_a_planted_file_that_ran_and_a_volume_that_changed(self):
        wrong = self.wrong(self.run_with('plants', 'volume'))
        self.assertEqual(wrong, {'planted files': ['ran: a.exe x.dll'],
                                 'cut off': ['the volume changed']})

    def test_a_plant_that_shows_nothing_proves_nothing(self):
        self.assertEqual(self.wrong(self.run_with('no plant')), {'planted files': [
            'the plant does not work with victim.exe',
            'the program did not get the planted environment']})

    def test_a_key_of_ours_beside_the_makers(self):
        wrong = self.wrong(self.run_with('keys'))["beside a maker's effect"]
        self.assertEqual(sorted(wrong), sorted(
            f'{named}: keys 1, packages 2' for named in (*infs.NAMED, 'every list')
            if named not in ('efx', 'postmix')))

    def test_a_status_that_promises_what_install_refuses(self):
        wrong = self.wrong(self.run_with('status'))
        self.assertEqual(wrong, {"beside a maker's effect": [
            f'{named}: status and install differ: Contour can be added here.\n'
            for named in ('efx', 'postmix')]})

    def test_a_tone_that_does_not_change_with_the_commands(self):
        wrong = self.wrong(self.run_with(turned=[-12.0] * 4 + [-7.0] + [-12.0] * 9))
        self.assertEqual(wrong, {'while it plays': ['heard: [-12]']})

    def test_an_hour_with_a_gap(self):
        same = [-7.0, -20.0]
        for course in ([None, *[same] * 4, None, *[same] * 4], [same] * 4 + [[-8.0, -20.0]] * 4,
                       [same] * 4 + [[-7.0, -21.0]] * 4):
            fake = self.run_with(course=course)
            self.assertEqual(self.wrong(fake), {'an hour': ['the level changed']})
            shutil.rmtree(self.folder)
            self.folder.mkdir()

    def test_a_few_seconds_of_a_busy_host_are_told_and_are_no_change(self):
        same, odd = [-7.0, -20.0], [-7.0, -18.0]
        self.assertEqual(installer.steady([None, *[same] * 20, odd, *[same] * 20])[1:],
                         (True, [odd]))
        self.assertFalse(installer.steady([same, odd] * 20)[1])
        self.assertFalse(installer.steady([same] * 100 + [odd] * 8)[1])  # at the end
        fake = self.run_with(course=[*[same] * 20, odd, *[same] * 20])
        self.assertEqual(self.wrong(fake), {})
        self.assertEqual(fake.results['contour.exe: an hour']['others'], [odd])

    def test_only_the_parts_that_are_named(self):
        fake = FakeInstaller(mock.Mock(home=self.folder))
        installer.run(fake, ['sleep'])
        self.assertEqual(sorted(fake.results), ['base', 'sleep'])

    def test_what_a_command_said(self):
        (self.folder / 'contour.txt').write_text(
            '\ufeff> install --yes\r\n= 0\r\nIt is on.\r\nAll of it.\r\n> status\r\n= -1\r\n',
            encoding='utf-8', newline='')
        self.assertEqual(installer.answers(self.folder), [
            ('install --yes', 0, 'It is on.\nAll of it.\n'), ('status', -1, '')])
        self.assertEqual(installer.refused(self.folder), ['status: -1: '])
        self.assertEqual(installer.refused(self.folder, 0), ['2 answers, not 1'])
        self.assertEqual(installer.refused(self.folder, 0, -1), [])
        self.assertEqual(installer.refused(self.folder, 0, -2), ['status: -1: '])

    def test_what_the_guest_says_is_heard_once(self):
        said, did = ['starting\nvtr: no\nvtr: go\n'], []
        running = mock.Mock()
        running.console = lambda: said[0]
        running.on = lambda: False

        def until_off(within, look):
            look()
            look()
            said[0] += 'vtr: go\n'
            look()
        running.until_off = until_off
        experiment.Experiment._watch(running, 5, on={'go': did.append})
        self.assertEqual(did, [running, running])

    def test_a_level_in_a_long_recording(self):
        path = self.folder / 'a.wav'
        sound.tone(path, 1000, -12, 2.5)
        with open(path, 'ab') as file:
            file.write(bytes(4 * 48000 * 2))
        found = sound.course(path, 1000)
        self.assertEqual([db and round(db) for db in found], [-12, -12, -12, None, None])

    def test_a_card_is_taken_out_and_put_in(self):
        running = machine.Running.__new__(machine.Running)
        running.qmp = mock.Mock()
        running.take_card_out()
        running.put_card_in()
        self.assertEqual(running.qmp.ask.call_args_list, [
            mock.call('device_del', id='card'),
            mock.call('device_add', driver='usb-audio', bus='usb.0', audiodev='sound',
                      id='card')])


class Experiment(InFolder):
    def run_with(self, takes, **more):
        vm = mock.Mock(home=self.folder)
        fake = FakeWindows(vm, takes, **more)
        with mock.patch.object(sound, 'ends', lambda path, hertz: [-7.0, -12.0]):
            return fake, fake.run(Path('a.iso'))

    def test_the_first_form_that_works_carries_contour(self):
        fake, text = self.run_with(lambda form, test_mode: form != 'pack-efx')
        self.assertIn('pack-efx: not heard (as it is 0 dB down, in test mode 0 dB down)', text)
        self.assertIn('pack-efx-settings', fake.starts)
        self.assertIn('pack-mfx: WORKS (as it is 6 dB down, in test mode 6 dB down)', text)
        self.assertFalse(fake.results['pack-mfx: alone']['test_mode'])
        self.assertNotIn('pack-efx: beside', fake.results)
        self.assertIn("beside a vendor's effect: both (3 dB before, 9 dB with ours)", text)
        self.assertIn('after its removal 0 dB down, and 0 places differ', text)
        self.assertIn('contour-knob', fake.starts)

    def test_another_card_gets_files_of_its_own(self):
        """The packages of the USB card are made here, so they arrive as texts."""
        def takes(form, test_mode):
            return form == 'card' or isinstance(form, dict) and 'quieter_ext.inf' in form \
                and USB_CARD in form['quieter_ext.inf']
        fake, _ = self.run_with(takes)
        found = fake.results['usb']
        del found['minutes']
        self.assertEqual(found, {
            'plain': 0, 'pack-efx': 0, 'pack-mfx': 0, 'card': 6,
            '8 channels': {'channels': 8, 'in the engine': True}})

    def test_test_mode_is_tried_when_it_is_refused_without(self):
        fake, text = self.run_with(lambda form, test_mode: test_mode)
        self.assertIn('card: WORKS (as it is 0 dB down, in test mode 6 dB down)', text)
        self.assertTrue(fake.results['card: alone']['test_mode'])
        fake.vm.secure_boot.assert_called_with(False)

    def test_when_nothing_works(self):
        fake, text = self.run_with(lambda form, test_mode: False)
        self.assertEqual(text.count('not heard'), 3)
        self.assertIn('contour: not run', text)
        self.assertIn('unsigned', fake.results)

    def test_what_a_removal_leaves_is_named_and_the_clock_is_not(self):
        fake, _ = self.run_with(lambda form, test_mode: True, keeps=True)
        self.assertEqual(fake.results['card: removed']['left'], ['state-oem.txt | quieter'])
        self.assertFalse(fake.results['card: removed']['same output'])

    def test_an_output_that_was_made_anew_is_the_same_place(self):
        found = []
        for guid in ('{609C0912-52b8-4138-8188-bff63b0678a3}',
                     '{d53b9ff2-24ff-447b-9b0b-0d01115f2bed}'):
            (self.folder / 'state-devices.txt').write_text(
                f'AudioEndpoint OK SWD\\MMDEVAPI\\{{0.0.0.00000000}}.{guid} Speakers')
            (self.folder / 'state-outputs.reg').write_text(
                f'[HKEY\\Audio\\Render\\{guid.lower()}]\n"a"="b"\n')
            found.append(experiment.state(self.folder))
            self.assertEqual(experiment.outputs(self.folder), [guid.lower()])
        self.assertEqual(found[0], found[1])
        self.assertIn(('state-outputs.reg', 'HKEY\\Audio\\Render\\output 1', '"a"'), found[0])

    def test_a_finished_part_is_not_done_again(self):
        self.run_with(lambda form, test_mode: True)
        again, text = self.run_with(lambda form, test_mode: False)
        self.assertEqual(again.starts, [])
        self.assertIn('WORKS', text)

    def test_a_part_is_done_again_when_that_is_asked(self):
        fake, _ = self.run_with(lambda form, test_mode: True)
        with self.assertRaisesRegex(machine.Stopped, 'not done yet: usbb; there are: setup'):
            fake.forget('usb', 'usbb')
        self.assertIn('usb', fake.results)
        fake.forget('usb')
        kept = json.loads((self.folder / 'results-1.json').read_text())
        self.assertIn('usb', kept)
        before = len(fake.starts)
        with mock.patch.object(sound, 'ends', lambda path, hertz: []):
            fake.run(Path('a.iso'))
        self.assertIn('usb-plain', fake.starts[before:])
        self.assertNotIn('contour-knob', fake.starts[before:])

    def test_a_script_of_ours_is_asked(self):
        built = self.folder / 'built'
        built.mkdir()
        for name in (*experiment.KIT, *experiment.ALSO, 'contour.exe', 'a.ps1', 'b.inf'):
            (built / name).write_text(name)
        vm = mock.Mock(home=self.folder)
        its = experiment.Experiment(vm, experiment.Files(built, built, built / 'contour.exe'))
        its.results = {'base': {'soft': -12.0}}
        seen = []

        def start(name, *steps):
            folder = its._folder(steps, {}, False)
            seen.append((name, sorted(path.name for path in (folder / 'ask').iterdir()),
                         json.loads((folder / 'job.json').read_text())['steps']))
            (self.folder / 'answer.txt').write_text('\ufeffhere\n', encoding='utf-8')
            return self.folder
        with mock.patch.object(its, 'start', start), \
                mock.patch.object(its, '_soft', lambda out: -18.0):
            said, drop, _ = its.ask(built / 'a.ps1', beside=[built / 'b.inf'])
            vm.restore.assert_called_once_with('base')
            its.ask(built / 'a.ps1', None)
            vm.restore.assert_called_once()
        self.assertEqual((said, drop), ('here\n', 6.0))
        self.assertEqual(seen[0], ('ask-a', ['a.ps1', 'b.inf'], [{'do': 'ask', 'script': 'a.ps1'}]))
        self.assertEqual(seen[1][1], ['a.ps1'])
        self.assertEqual(its._beside, [])  # a later start is not given them

    def test_a_run_keeps_what_was_built_when_it_began(self):
        built, kept = self.folder / 'built', self.folder / 'kept'
        for folder in (built, kept):
            folder.mkdir()
        (kept / 'of an old run').write_text('')
        files = experiment.Files(built, built, built / 'contour.exe')
        self.assertEqual(len(files.missing()), len(experiment.KIT) + len(files.built()))
        for path in files.built():
            path.write_text('first')
        its = files.kept(kept)
        for path in files.built():
            path.write_text('second')
        self.assertEqual({path.read_text() for path in its.built()}, {'first'})
        self.assertEqual({path.parent for path in its.built()}, {kept})
        self.assertEqual(len(list(kept.iterdir())), len(its.built()))
        self.assertEqual(its.kit, built)

    def test_a_vendor_that_is_named_alone(self):
        fake, _ = self.run_with(lambda form, test_mode: True)
        before = len(fake.starts)
        installer.run(fake, ['beside a vendor named as efx', 'loud bass without an effect'])
        starts = fake.starts[before:]
        found = fake.results['beside a vendor named as efx']
        self.assertEqual((found['vendor'], found['with ours'], found['both heard']), (3, 9, True))
        self.assertEqual(starts[:6], ['restore base', 'efx-vendor', 'efx-vendor-play',
                                      'efx-quieter', 'efx-quieter-play', 'restore base'])
        # One of them alone is not both, whichever it is.
        for drops in ([3, 3], [3, 6], [0, 6]):
            with mock.patch.object(fake, '_drop', lambda out, left=iter(drops): next(left)):
                self.assertFalse(installer.beside(fake, 'sfx')['both heard'])
        self.assertIn('loud bass without an effect: ', installer.report(fake.results))

    def test_the_registry_of_an_export(self):
        text = ('Windows Registry Editor Version 5.00\r\n\r\n[HKEY\\A]\r\n"b"=hex:01,\\\r\n'
                '  02\r\n@="c"\r\n\r\n[HKEY\\D]\r\n')
        (self.folder / 'state-a.reg').write_bytes(b'\xff\xfe' + text.encode('utf-16-le'))
        self.assertEqual(experiment.state(self.folder), {
            ('state-a.reg', 'HKEY\\A', ''): '', ('state-a.reg', 'HKEY\\A', '"b"'): 'hex:01,  02',
            ('state-a.reg', 'HKEY\\A', '@'): '"c"', ('state-a.reg', 'HKEY\\D', ''): ''})

    def test_a_drop_says_which_effects_run(self):
        self.assertEqual([experiment.verdict(drop) for drop in (0.1, 2.9, 6.2, 9.0, 4.5, None)],
                         ['none', "the vendor's alone", 'ours alone', 'both', 'not clear',
                          'not clear'])

    def test_every_step_is_one_of_the_scripts(self):
        source = ''.join((ROOT / f'tools/winvm/{name}.py').read_text()
                         for name in ('experiment', 'installer'))
        script = ''.join((ROOT / f'tools/winvm/guest/{name}.ps1').read_text()
                         for name in ('job', 'installer'))
        asked = set(re.findall(r"step\(\s*'(\w+)'", source))
        self.assertGreater(len(asked), 8)
        self.assertLessEqual(asked, set(re.findall(r'^function Do-(\w+)', script, re.M)))


def udf_disc(images, name='install.wim'):
    """A UDF image with sources/`name`: a WIM file with this list. Its volume starts at 300."""
    sectors = {}

    def put(number, kind, *fields):
        raw = bytearray(2048)
        struct.pack_into('<H', raw, 0, kind)
        for at, form, value in fields:
            struct.pack_into(form, raw, at, value)
        sectors[number] = raw
        return raw

    def file(block, size, extents):
        """An entry with short addresses: (bytes, block) of each part."""
        raw = put(300 + block, 261, (56, '<Q', size), (172, '<I', 8 * len(extents)))
        for i, part in enumerate(extents):
            struct.pack_into('<II', raw, 176 + 8 * i, *part)

    def folder(block, entries):
        raw = b''
        for word, target in entries:
            letters = b'\x08' + word.encode() if word else b''
            head = bytearray(38)
            struct.pack_into('<H', head, 0, 257)
            head[18:20] = bytes([2 if word else 10, len(letters)])
            struct.pack_into('<I', head, 24, target)
            raw += bytes(head) + letters
            raw += bytes(-len(raw) % 4)
        file(block, len(raw), [(len(raw), block + 1)])
        sectors[301 + block] = raw.ljust(2048, b'\0')

    text = f'<WIM>{images}</WIM>'.encode('utf-16')
    head = bytearray(208)
    head[:8] = b'MSWIM\0\0\0'
    struct.pack_into('<QQ', head, 72, len(text) | 2 << 56, 3000)
    wim = bytes(head).ljust(3000, b'\0') + text
    put(256, 2, (16, '<I', 4 * 2048), (20, '<I', 257))
    put(257, 5, (188, '<I', 300))
    put(258, 6, (212, '<I', 2048), (252, '<I', 0))
    put(259, 8)
    put(300, 256, (404, '<I', 1))
    folder(1, [('', 1), ('Sources', 3)])
    folder(3, [('', 1), (name, 5)])
    # In two parts, the second before the first.
    file(5, len(wim), [(2048, 20), (len(wim) - 2048, 10)])
    sectors[320] = wim[:2048]
    for i in range(2048, len(wim), 2048):
        sectors[310 + i // 2048 - 1] = wim[i:i + 2048].ljust(2048, b'\0')
    return b''.join(bytes(sectors.get(i, bytes(2048))) for i in range(321))


def image(index=1, edition='EnterpriseEval', arch=9, language='en-US'):
    return (f'<IMAGE INDEX="{index}"><NAME>W</NAME><WINDOWS><ARCH>{arch}</ARCH>'
            f'<EDITIONID>{edition}</EDITIONID><LANGUAGES><LANGUAGE>{language}</LANGUAGE>'
            '</LANGUAGES><VERSION><BUILD>26300</BUILD><SPBUILD>7</SPBUILD></VERSION>'
            '</WINDOWS></IMAGE>')


class Disc(InFolder):
    def wrong(self, raw):
        path = self.folder / 'a.iso'
        path.write_bytes(raw)
        return disc.wrong(path)

    def test_the_evaluation_is_taken_from_either_file(self):
        self.assertEqual(self.wrong(udf_disc(image())), [])
        self.assertEqual(self.wrong(udf_disc(image(), 'install.esd')), [])
        self.assertEqual(disc.windows(self.folder / 'a.iso')[0]['build'], '26300.7')

    def test_another_windows_is_refused(self):
        for other in (image(edition='Enterprise'), image(arch=12), image(language='de-DE'),
                      image(edition='Education') + image(index=3), image(index=2), ''):
            with self.subTest(other[:60]):
                self.assertTrue(self.wrong(udf_disc(other)))

    def test_what_is_not_a_whole_disc_is_refused(self):
        self.assertTrue(disc.wrong(self.folder / 'none.iso'))
        good = udf_disc(image())
        for raw in (b'', bytes(40000), bytes(len(good)), good[:-2048],
                    udf_disc(image(), 'other.wim'), udf_disc('<IMAGE>'),
                    udf_disc('<!DOCTYPE x>' + image())):
            self.assertTrue(self.wrong(raw))

    def test_a_damaged_disc_is_a_sentence_and_no_exception(self):
        good = udf_disc(image())
        # Every byte of the structures that has a value, one at a time.
        for at in [i for i, value in enumerate(good) if value and i < 306 * 2048]:
            raw = bytearray(good)
            raw[at] = 0xFF
            self.assertIsInstance(self.wrong(raw), list)


class Command(InFolder):
    def test_a_path_too_long_for_a_socket_is_refused(self):
        self.assertTrue(any('too long' in line for line in
                            winvm.missing(Path('/' + 'x' * 100), self.folder)))

    def test_the_images_are_with_the_rest_unless_said(self):
        self.assertEqual(winvm.parse(['--home', '/a', 'check']).images, Path('/a'))
        self.assertEqual(winvm.parse(['--home', '/a', '--images', '/b', 'check']).images,
                         Path('/b'))

    def test_a_machine_that_stops_is_a_sentence_and_a_status(self):
        said = io.StringIO()
        with mock.patch.object(winvm, 'missing', lambda *_: ['no disc']), \
                contextlib.redirect_stderr(said):
            self.assertEqual(winvm.main(['--home', str(self.folder), 'check']), 1)
        self.assertEqual(said.getvalue(), 'winvm: no disc\n')


if __name__ == '__main__':
    unittest.main()
