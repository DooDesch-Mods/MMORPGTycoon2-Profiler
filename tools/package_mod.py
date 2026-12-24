"""Package only the Profiler plugin and its public documentation."""
from pathlib import Path, PurePosixPath
import argparse
import hashlib
import json
import zipfile

ROOT = Path(__file__).resolve().parents[1]
PREFIX = 'mods/doodesch.profiler/'
FILES = ('MT2Profiler.dll', 'mod.json', 'README.md', 'LICENSE.md',
         'THIRD_PARTY_NOTICES.md', 'docs/measurements.md', 'tools/compare_reports.py',
         'licenses/MT2Framework-LICENSE', 'licenses/nlohmann-json-LICENSE.MIT',
         'assets/brand/banner.png', 'assets/screenshots/live.png',
         *(f'assets/bar_{step:02d}.png' for step in range(21)))


def source_of(name, binary):
    if name == 'MT2Profiler.dll':
        return binary
    return ROOT / name.replace('assets/bar_', 'assets/bars/bar_')


def verify_archive(path):
    with zipfile.ZipFile(path) as archive:
        names = archive.namelist()
        if len(names) != len(set(names)) or set(names) != {PREFIX + name for name in FILES}:
            raise ValueError('Profiler ZIP inventory differs from the public allowlist')
        if archive.testzip():
            raise ValueError('Profiler ZIP CRC failed')
        for name in names:
            parts = PurePosixPath(name).parts
            if '..' in parts or ':' in name or name.startswith('/'):
                raise ValueError('Unsafe Profiler ZIP path')
        manifest = json.loads(archive.read(PREFIX + 'mod.json'))
        if (manifest['id'], manifest['type'], manifest['entry'], manifest['api_version'], manifest['multiplayer']) != (
                'doodesch.profiler', 'native', 'MT2Profiler.dll', '1.0.0', 'local'):
            raise ValueError('Profiler manifest contract differs')
        return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, default=ROOT/'build/package/doodesch.profiler/Release/MT2Profiler.dll')
    args = parser.parse_args()
    version = json.loads((ROOT/'mod.json').read_text(encoding='utf-8'))['version']
    sources = {name: source_of(name, args.binary) for name in FILES}
    for name, source in sources.items():
        if not source.is_file():
            raise ValueError('Required Profiler input missing: ' + name)
    output = ROOT/'dist'
    output.mkdir(exist_ok=True)
    archive = output/f'MT2Profiler-{version}-windows-x64.zip'
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as stream:
        for name, source in sources.items():
            stream.write(source, PREFIX + name)
    verify_archive(archive)
    hashes = {name: hashlib.sha256(source.read_bytes()).hexdigest() for name, source in sources.items()}
    receipt = {'version': version, 'archive': str(archive), 'files': hashes,
               'sha256': hashlib.sha256(archive.read_bytes()).hexdigest(), 'bytes': archive.stat().st_size}
    evidence = ROOT/'artifacts'
    evidence.mkdir(exist_ok=True)
    (evidence/'package.json').write_text(json.dumps(receipt, indent=2)+'\n', encoding='utf-8')
    print(json.dumps(receipt, indent=2))


if __name__ == '__main__':
    main()
