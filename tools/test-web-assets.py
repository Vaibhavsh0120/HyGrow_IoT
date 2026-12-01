"""Validate offline dashboard assets, markup and release metadata without a board."""
import argparse
import gzip
from html.parser import HTMLParser
import json
from pathlib import Path
import re
import runpy
import subprocess
from tempfile import TemporaryDirectory
from urllib.parse import urlsplit, unquote

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / 'data'


class Markup(HTMLParser):
    def __init__(self):
        super().__init__()
        self.ids = set()
        self.links = []

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if 'id' in attrs:
            assert attrs['id'] not in self.ids, f'Duplicate HTML id: {attrs["id"]}'
            self.ids.add(attrs['id'])
        if tag in ('script', 'link', 'img'):
            value = attrs.get('src') or attrs.get('href')
            if value:
                self.links.append(value)


def require_local_asset(value, parent=DATA):
    parts = urlsplit(value)
    assert not parts.scheme and not parts.netloc, f'Offline page has remote asset: {value}'
    path = ((DATA / unquote(parts.path).lstrip('/')) if parts.path.startswith('/') else (parent / unquote(parts.path))).resolve()
    assert path.is_relative_to(DATA.resolve()) and path.is_file(), f'Missing asset: {value}'
    return path


def check_version_bump(previous_revision, version):
    if not previous_revision or not previous_revision.strip('0'):
        return

    shipped_files = (
        'HyGrow_IoT.ino', 'src', 'data', 'config.h', 'platformio.ini',
        'partitions.csv', 'tools/esp32s3-toolchain.py', 'tools/build-web-assets.py',
        'tools/pio-web-doctor.py',
    )
    changed = subprocess.check_output(
        ['git', 'diff', '--name-only', previous_revision, 'HEAD', '--', *shipped_files],
        cwd=ROOT, text=True,
    )
    if not changed:
        return

    previous_version = subprocess.check_output(
        ['git', 'show', f'{previous_revision}:VERSION'], cwd=ROOT, text=True,
    ).strip()
    if tuple(map(int, version.split('.'))) <= tuple(map(int, previous_version.split('.'))):
        raise SystemExit(f'Firmware or Web Doctor changed. Bump VERSION above {previous_version} and regenerate Web Doctor assets.')


def check_embedded_assets(build_tools, required_paths):
    with TemporaryDirectory() as directory:
        header = Path(directory) / 'web_doctor_assets.generated.h'
        build_tools['embed_assets'](header)
        source = header.read_text(encoding='utf-8')

    records = dict(re.findall(r'^    \{"/([^"]+)", "[^"]+", (webAsset\d+),', source, re.MULTILINE))
    payloads = {
        name: bytes.fromhex(' '.join(re.findall(r'0x([\da-f]{2})', values)))
        for name, values in re.findall(r'(webAsset\d+(?:Gzip)?)\[\] PROGMEM = \{([^}]+)\};', source)
    }
    assert required_paths <= records.keys(), f'Missing embedded URLs: {required_paths - records.keys()}'
    for path, symbol in records.items():
        expected = (DATA / path).read_bytes()
        assert payloads[symbol] == expected, f'Stale embedded asset: {path}'
        if path in build_tools['ASSETS']:
            assert gzip.decompress(payloads[symbol + 'Gzip']) == expected, f'Stale embedded gzip: {path}'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--previous-revision', help='Require a version bump for firmware and Web Doctor changes since this Git revision.')
    args = parser.parse_args()
    html = (DATA / 'index.html').read_text(encoding='utf-8')
    markup = Markup()
    markup.feed(html)
    local_assets = set()
    for value in markup.links:
        local_assets.add(require_local_asset(value).relative_to(DATA).as_posix())
    css = (DATA / 'css/style.css').read_text(encoding='utf-8')
    for value in re.findall(r'url\([\x22\x27]?([^\x22\x27)]+)', css):
        local_assets.add(require_local_asset(value, DATA / 'css').relative_to(DATA).as_posix())
    manifest = json.loads((DATA / 'manifest.json').read_text(encoding='utf-8'))
    for icon in manifest['icons']:
        local_assets.add(require_local_asset(icon['src']).relative_to(DATA).as_posix())
    build_tools = runpy.run_path(str(ROOT / 'tools/build-web-assets.py'))
    assets = build_tools['ASSETS']
    for name in assets:
        source = DATA / name
        assert gzip.decompress(source.with_name(source.name + '.gz').read_bytes()) == source.read_bytes(), f'Stale gzip: {name}'
    header = (ROOT / 'src/core/telemetry.h').read_text(encoding='utf-8')
    version = re.search(r'#define HYGROW_FIRMWARE_VERSION "([^\x22]+)"', header).group(1)
    assert (ROOT / 'VERSION').read_text(encoding='utf-8').strip() == version, 'VERSION differs from firmware metadata'
    assert set(re.findall(r'\?v=([^\x22]+)', html)) == {version}, 'Dashboard cache version differs from firmware'
    check_embedded_assets(build_tools, local_assets | set(assets) | {'manifest.json'})
    check_version_bump(args.previous_revision, version)
    print(f'Offline asset links, unique HTML IDs, manifest/fonts, embedded bundle, {len(assets)} gzip copies, and firmware {version} metadata passed.')


if __name__ == '__main__':
    main()
