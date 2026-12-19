"""Validate archives and synthetic tasks from the packaged binary."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import wave


def sha256(path: Path) -> str:
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def verify_reports(directory: Path, windows_only=False):
    platforms = {'windows-x64', 'windows-arm64'}
    if not windows_only:
        platforms.add('macos-arm64')
    seen = set()
    revisions = set()
    for path in directory.glob('*verification.json'):
        report = json.loads(path.read_text(encoding='utf-8'))
        assert report['passed'], path
        assert report['platform'] not in seen, 'Duplicate platform report'
        seen.add(report['platform'])
        revisions.add(report['revision'])
        name = report['archive']
        assert Path(name).name == name and name.endswith('.7z'), name
        archive = directory / name
        assert sha256(archive) == report['sha256'], archive
        checksum = archive.with_suffix('.7z.sha256').read_text(encoding='utf-8').strip()
        assert checksum == report['sha256'] + '  ' + name, archive
    assert seen == platforms, f'Expected {platforms}, got {seen}'
    assert len(revisions) == 1, 'Platform packages must have the same source revision'
    if os.environ.get('GITHUB_SHA'):
        assert revisions == {os.environ['GITHUB_SHA']}, 'Reports do not match the Release commit'


def verify_archive(archive: Path):
    seven = shutil.which('7z') or shutil.which('7zz') or shutil.which('7za')
    if not seven:
        raise RuntimeError('7-Zip is required to verify a Release archive')
    subprocess.run([seven, 't', str(archive)], check=True, capture_output=True)
    root = Path(__file__).resolve().parents[2]
    test_root = root / 'build' / 'release-validation'
    test_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='package-', dir=test_root) as temporary:
        temporary = Path(temporary)
        subprocess.run([seven, 'x', '-y', f'-o{temporary}', str(archive)], check=True, capture_output=True)
        executables = list(temporary.glob('*/MiaCode.exe'))
        if not executables:
            executables = list(temporary.glob('*/MiaCode.app/Contents/MacOS/MiaCode'))
        assert len(executables) == 1, 'Exactly one packaged entry point is required'
        executable = executables[0]
        package = executable.parent if os.name == 'nt' else executable.parents[3]
        runtime = package / 'runtime'
        (runtime / 'config').mkdir(parents=True, exist_ok=True)
        if os.name != 'nt':
            (package / 'StickingPackage.marker').write_text('MiaCodeSticking.package.v1\n')
        environment = os.environ.copy()
        for key in ('QT_PLUGIN_PATH', 'QT_QPA_PLATFORM_PLUGIN_PATH', 'QML_IMPORT_PATH', 'QML2_IMPORT_PATH'):
            environment.pop(key, None)
        environment['MIACODE_HAND_ORDER_RUNTIME_ROOT'] = str(runtime)
        # Exercise plugins shipped in the actual package, without borrowing SDK
        # plugins. The renderer uses hidden capture surfaces on the native QPA.
        environment['QT_QPA_PLATFORM'] = 'windows' if os.name == 'nt' else 'cocoa'
        environment['QT_FORCE_STDERR_LOGGING'] = '1'
        environment['MIACODE_SKIP_PREFLIGHT'] = '1'
        fixture = temporary / '合成 chart'
        fixture.mkdir()
        chart = fixture / 'maidata.txt'
        chart.write_text('&title=Synthetic verification\n&artist=Fixture\n&first=0\n&lv_4=1\n'
                         '&inote_4=(120){4},,,,1~l,2b~r,3h[4:1],4-6[4:1],(150)5,6,7,8,\nE\n', encoding='utf-8')
        with wave.open(str(fixture / 'track.wav'), 'wb') as audio:
            audio.setnchannels(2)
            audio.setsampwidth(2)
            audio.setframerate(48000)
            audio.writeframes(b'\0' * (48000 * 8 * 4))
        checks = []

        def invoke(*arguments, expected=0):
            process = subprocess.run([str(executable), *map(str, arguments)], env=environment,
                                     cwd=fixture, capture_output=True, text=True, encoding='utf-8',
                                     errors='replace', timeout=180)
            if process.returncode != expected:
                raise RuntimeError(f'{arguments}: exit {process.returncode}\n{process.stdout}\n{process.stderr}')
            checks.append([str(arg).replace(str(temporary), '<fixture>') for arg in arguments[:3]])
            return process.stdout

        invoke('--help')
        version = json.loads(invoke('--version', '--json'))['data']['version']
        assert archive.name.startswith(f'Miacode_EX_{version}_'), (version, archive.name)
        identity = (package / 'README_STICKING_ZH.md').read_text(encoding='utf-8-sig').splitlines()
        if os.name == 'nt' and os.environ.get('MIACODE_RELEASE_CHANNEL') == 'release':
            revision = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root, text=True).strip()
            assert revision == os.environ.get('GITHUB_SHA', revision), 'Release source revision changed'
            assert f'- Version: {version}' in identity and '- Channel: release' in identity, archive
            assert f'- Git revision: {revision[:12]}' in identity, 'Packaged revision does not match source'
            assert '- Git dirty: 0' in identity, 'Release must come from a clean checkout'
        invoke('capabilities', '--json')
        invoke('stats', '--chart', chart, '--difficulty', 4, '--json', expected=77)
        preferences = runtime / 'config' / 'preferences_v2.json'
        preferences.write_text(json.dumps({'command_line': {'enabled': True}}), encoding='utf-8')
        stats = json.loads(invoke('stats', '--chart', chart, '--difficulty', 4,
                                  '--hand-order', 'annotated', '--json'))
        assert stats['handOrderExportMode'] == 'annotated', 'Annotated export requires no grant'
        assert not (fixture / 'maidata_sticking.txt').exists(), 'Reading a chart created a copy'
        invoke('presets', 'list', '--json')
        bpm = fixture / 'bpm.txt'
        invoke('export', 'bpm', '--chart', chart, '--difficulty', 4, '--output', bpm, '--json')
        assert bpm.is_file() and '120' in bpm.read_text(encoding='utf-8')
        cover = fixture / 'cover.png'
        invoke('export', 'cover', '--chart', chart, '--difficulty', 4, '--output', cover,
               '--time', 2.5, '--json')
        assert cover.read_bytes()[:8] == b'\x89PNG\r\n\x1a\n'
        video = fixture / 'video.mp4'
        invoke('export', 'video', '--chart', chart, '--difficulty', 4, '--output', video,
               '--width', 640, '--height', 360, '--fps', 30, '--start', 2, '--duration', 1,
               '--show-bpm', '--show-cps', '--hand-order', 'annotated', '--json')
        assert video.is_file() and video.stat().st_size > 1024
        before = sha256(video)
        invoke('export', 'video', '--chart', chart, '--difficulty', 4, '--output', video,
               '--duration', 1, '--json', expected=3)
        assert sha256(video) == before, 'Output conflict changed an existing video'
        report = {'passed': True, 'platform': os.environ.get('CI_PLATFORM', 'windows-x64'),
                  'archive': archive.name, 'sha256': sha256(archive), 'checks': checks,
                  'revision': subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=root, text=True).strip(),
                  'manualGuiTest': False}
    archive.with_suffix(archive.suffix + '.sha256').write_text(
        report['sha256'] + '  ' + archive.name + '\n', encoding='utf-8')
    archive.with_name(archive.stem + '-verification.json').write_text(
        json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    # Hosted Windows shells may use cp1252. The artifact is UTF-8, while the
    # console envelope escapes Unicode so a successful verification stays so.
    print(json.dumps(report, ensure_ascii=True))


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--dist', type=Path)
    parser.add_argument('--verify-reports', type=Path)
    parser.add_argument('--windows-only', action='store_true',
                        help='Require both Windows packages when verifying a Windows-only release')
    args = parser.parse_args()
    if args.verify_reports:
        verify_reports(args.verify_reports, windows_only=args.windows_only)
    elif args.dist:
        archives = list(args.dist.resolve().glob('*.7z'))
        assert len(archives) == 1, 'Expected one platform archive in the staging directory'
        verify_archive(archives[0])
    else:
        parser.error('--dist or --verify-reports is required')
