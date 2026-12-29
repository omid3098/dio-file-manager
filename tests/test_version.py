"""Build identity refreshes on commits, tags and uncommitted changes."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

SCRIPT = Path(__file__).resolve().parents[1] / 'cmake/version.cmake'


def run(*args, cwd):
    return subprocess.check_output(args, cwd=cwd, text=True,
                                   creationflags=subprocess.CREATE_NO_WINDOW).strip()


def read_macros(header):
    return dict(line.split(maxsplit=2)[1:] for line in header.read_text().splitlines())


def check_packed(exe, header):
    import ctypes as c
    macros = read_macros(header)
    version = c.WinDLL('version')
    size = version.GetFileVersionInfoSizeW(exe, None)
    assert size > 0, f'No VERSIONINFO in {exe}'
    data = c.create_string_buffer(size)
    assert version.GetFileVersionInfoW(exe, 0, size, data)
    expected = dict(CompanyName='Omid Saadat', FileDescription='Dio File Manager',
                    InternalName='dio-file-manager', OriginalFilename='dio-file-manager.exe',
                    LegalCopyright='Copyright (c) 2026 Omid Saadat. MIT License.',
                    ProductName='Dio File Manager', FileVersion=macros['DFM_VERSION_DOTTED'].strip('"'),
                    ProductVersion=macros['DFM_VERSION'].strip('"'))
    value, length = c.c_void_p(), c.c_uint()
    for key, want in expected.items():
        path = '\\StringFileInfo\\040904B0\\' + key
        assert version.VerQueryValueW(data, path, c.byref(value), c.byref(length)), key
        got = c.wstring_at(value.value)
        assert got == want, (key, got, want)
    print('PASS packed VERSIONINFO', expected)


def main():
    with tempfile.TemporaryDirectory(dir=os.environ.get('DFM_TEST_WORK')) as folder:
        repo = Path(folder)
        run('git', 'init', '-q', cwd=repo)
        run('git', 'config', 'user.email', 'test@example.invalid', cwd=repo)
        run('git', 'config', 'user.name', 'Version test', cwd=repo)
        source = repo / 'source'
        source.write_text('one')
        run('git', 'add', 'source', cwd=repo)
        run('git', 'commit', '-qm', 'one', cwd=repo)
        header = repo / 'version.h'

        def version(numbers, release=''):
            run('cmake', f'-DSOURCE_DIR={repo}', f'-DOUTPUT={header}',
                f'-DRELEASE_VERSION={release}', '-P', str(SCRIPT), cwd=repo)
            macros = read_macros(header)
            for name, value in zip(('MAJOR', 'MINOR', 'PATCH'), numbers.split('.')):
                assert macros['DFM_VERSION_' + name] == value, macros
            assert macros['DFM_VERSION_DOTTED'] == f'"{numbers}.0"', macros
            return macros['DFM_VERSION'].strip('"')

        short = run('git', 'rev-parse', '--short=7', 'HEAD', cwd=repo)
        assert version('0.0.0') == short
        run('git', 'tag', 'v1.2.3', cwd=repo)
        assert version('1.2.3') == 'v1.2.3'
        stamp = header.stat().st_mtime_ns
        assert version('1.2.3') == 'v1.2.3' and header.stat().st_mtime_ns == stamp
        source.write_text('two')
        assert version('1.2.3') == f'v1.2.3 +{short}*'
        run('git', 'commit', '-qam', 'two', cwd=repo)
        short2 = run('git', 'rev-parse', '--short=7', 'HEAD', cwd=repo)
        assert short2 != short and version('1.2.3') == f'v1.2.3 +{short2}'
        assert version('1.2.4', 'v1.2.4') == 'v1.2.4'  # workflow creates this tag after building
        assert version('1.2.3') == f'v1.2.3 +{short2}'
        # Published releases can live on a branch outside the local build's ancestry.
        run('git', 'checkout', '-q', '--orphan', 'published', cwd=repo)
        run('git', 'commit', '-qm', 'published', cwd=repo)
        for tag in ('v1.2.9', 'v1.2.11', 'v99.0.0-preview'):
            run('git', 'tag', tag, cwd=repo)
        run('git', 'checkout', '-q', '--detach', short2, cwd=repo)
        assert version('1.2.11') == f'v1.2.11 +{short2}'
        source.write_text('three')
        assert version('1.2.11') == f'v1.2.11 +{short2}*'
    print('PASS: untagged, release, dirty, new commit, unchanged header, workflow release and highest disconnected release')


if __name__ == '__main__':
    if len(sys.argv) > 1:
        check_packed(sys.argv[1], Path(sys.argv[2]))
    main()
