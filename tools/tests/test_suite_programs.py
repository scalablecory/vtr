"""benchmarks/suite/programs.py: which program answers a row of the suite, and with which settings.
Mutations: tools/tests/suite_programs_mutations.json."""
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SUITE = ROOT / 'benchmarks/suite'
sys.path.insert(0, str(SUITE))
import database  # noqa: E402
import programs  # noqa: E402

OPPONENTS = ('tokio', 'aspnet')


class Programs(unittest.TestCase):
    def test_the_shops_rows_have_the_shops_with_the_suites_own_settings(self):
        for server in ('vtr', *OPPONENTS):
            row = programs.of_row(server, 'browse')
            self.assertEqual(Path(row.program).name, 'shop')
            self.assertEqual((row.arguments, row.postgres), (['--connections', '20'], {}))

    def test_techempowers_tests_have_the_entries_programs_which_choose_their_connections(self):
        for server in OPPONENTS:
            for test in programs.TECHEMPOWER:
                row = programs.of_row(server, test)
                self.assertEqual(Path(row.program).name, 'techempower')
                self.assertEqual((row.arguments, row.postgres), ([], database.TECHEMPOWER))

    def test_vtrs_shop_answers_techempowers_tests_from_the_same_database_settings(self):
        shop, row = (programs.of_row('vtr', name) for name in ('browse', 'fortunes'))
        self.assertEqual((row.name, row.arguments), (shop.name, shop.arguments))
        self.assertEqual(row.postgres, database.TECHEMPOWER)

    def test_vtrs_programs_are_built_by_presets_and_for_this_processor_in_techempowers_rows(self):
        presets = {each['name']: each for each in json.loads(
            (ROOT / 'CMakePresets.json').read_text(encoding='utf-8'))['configurePresets']}
        for scenario, native in (('browse', False), ('db', True)):
            for windows in (False, True):
                row = programs.of_row('vtr', scenario, windows)
                preset = row.program.split('/')[1]
                self.assertEqual(row.target, 'tools/check.py build -p %s shop' % preset)
                self.assertEqual('-march=native' in json.dumps(presets[preset]), native)

    def test_the_load_tool_has_each_test_by_this_name(self):
        text = (SUITE / 'load/scenario.cpp').read_text(encoding='utf-8')
        told = re.findall(r'\{"([a-z-]+)", "TechEmpower\'s test', text)
        self.assertEqual(sorted(told), sorted(programs.TECHEMPOWER))

    def test_the_build_script_knows_each_target(self):
        text = (SUITE / 'servers/build.py').read_text(encoding='utf-8')
        with mock.patch.object(programs, 'folder_on_windows', lambda: '/there'):
            for server in OPPONENTS:
                for scenario in ('browse', 'db'):
                    for windows in (False, True):
                        row = programs.of_row(server, scenario, windows)
                        script, target = row.target.split()
                        self.assertTrue((ROOT / script).exists())
                        self.assertEqual(target.endswith('-windows'), windows)
                        self.assertIn("\n    '%s': (" % target, text)

    def test_windows_has_the_same_programs_in_the_folder_of_this_checkout_there(self):
        with mock.patch.object(programs, 'folder_on_windows', lambda: '/there'):
            rows = [programs.of_row(server, 'json', windows=True) for server in ('vtr', *OPPONENTS)]
        self.assertEqual([row.program for row in rows], [
            'build/windows-clang-native/vtr/shop/shop.exe',
            '/there/tokio/release/techempower.exe',
            '/there/aspnet-techempower/publish/techempower/release_win-x64/techempower.exe'])
        self.assertEqual([row.postgres for row in rows], 3 * [database.TECHEMPOWER])

    def test_each_program_has_a_name_and_sources_of_its_own(self):
        rows = [programs.of_row(server, scenario) for server in ('vtr', *OPPONENTS)
                for scenario in ('browse', 'db')]
        # vtr's one shop is built twice.
        self.assertEqual(len({row.name for row in rows}) + 1, len({row.program for row in rows}))
        for row in rows:
            self.assertTrue((SUITE / 'servers' / row.sources).is_dir())

    def test_judged_json_knows_each_program(self):
        judged = json.loads((SUITE / 'judged.json').read_text(encoding='utf-8'))
        self.assertEqual(sorted(judged), sorted({
            programs.of_row(server, scenario).name for server in ('vtr', *OPPONENTS)
            for scenario in ('browse', 'db')}))

    def test_a_program_has_the_environment_that_its_sources_ask_for(self):
        row = programs.of_row('aspnet', 'json')
        with tempfile.TemporaryDirectory() as root, mock.patch.object(programs, 'ROOT', root):
            note = Path(root, row.program + '.sources')
            note.parent.mkdir(parents=True)
            note.write_text(json.dumps({'server': 'aspnet-techempower'}), encoding='utf-8')
            asked = json.loads((SUITE / 'servers/aspnet-techempower/environment.json').read_text(
                encoding='utf-8'))
            self.assertEqual(row.environment, asked)
            self.assertIn('DOTNET_ReadyToRun', asked)


if __name__ == '__main__':
    unittest.main()
