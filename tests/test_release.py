import json
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import nexus_release
import release_delivery
from package_mod import FILES, PREFIX, verify_archive


class ReleaseTests(unittest.TestCase):
    def test_profiler_destination_and_announcement_stay_product_specific(self):
        target = nexus_release.targets()['profiler']
        self.assertEqual(target['file_id'], '8176320')
        payload = release_delivery.discord_payload({'product':'profiler','version':'0.1.0',
            'notes':'### Added\n\n- Record captures.',
            'release_url':'https://github.com/'+nexus_release.REPOSITORY+'/releases/tag/v0.1.0',
            'nexus_url':'https://www.nexusmods.com/mmorpgtycoon2/mods/27'})
        embed = payload['embeds'][0]
        self.assertEqual(embed['title'], 'MT2 Profiler 0.1.0')
        self.assertIn('MMORPGTycoon2-Profiler/main/assets/brand/icon.png',embed['thumbnail']['url'])
        self.assertEqual(embed['footer']['text'],'MMORPG Tycoon 2 - MMORPGTycoon2-Profiler')

    def test_changelog_lead_fits_the_nexus_file_description(self):
        version = json.loads((ROOT/'mod.json').read_text(encoding='utf-8'))['version']
        notes = nexus_release.section((ROOT/'CHANGELOG.md').read_text(encoding='utf-8'), 'profiler', version)
        self.assertIn('MT2 Mod Framework', nexus_release.file_description(notes, version))
        with self.assertRaises(ValueError): nexus_release.file_description('x'*256, version)
        with self.assertRaises(ValueError): nexus_release.file_description('### Added\n\n- Item', version)

    def test_package_refuses_extra_payload_and_wrong_plugin(self):
        scratch=ROOT/'artifacts/release-tests'
        scratch.mkdir(parents=True,exist_ok=True)
        with tempfile.TemporaryDirectory(dir=scratch) as directory:
            for extra, identifier in ((True,'doodesch.profiler'),(False,'foreign.plugin')):
                path=Path(directory)/'plugin.zip'
                with zipfile.ZipFile(path,'w') as archive:
                    for name in FILES:
                        data=(ROOT/name).read_bytes() if name=='mod.json' else b'fixture'
                        if name=='mod.json':
                            manifest=json.loads(data);manifest['id']=identifier;data=json.dumps(manifest).encode()
                        archive.writestr(PREFIX+name,data)
                    if extra:archive.writestr('../foreign.dll',b'foreign')
                with self.assertRaises(ValueError):verify_archive(path)


if __name__=='__main__':
    unittest.main()
