"""Save, cascade and reopen real windows on a private desktop only."""
from contextlib import contextmanager
import ctypes as C
from ctypes import wintypes as W
import os
from pathlib import Path
import subprocess
import sys

from PIL import Image

os.environ.setdefault('DFM_USE_WORK', str(Path(__file__).resolve().parents[2] / '.agent-work/use-checks/winplace_smoke'))
from chrome_smoke import Geo, HTMAXBUTTON, PANE, near, pixel
from input_smoke import App, EXE, K, ROOT, U, WORK, desktop, set_test_temp

GUARD = Path.home() / '.dio-kit/personal/tools/gaming.py'
if not GUARD.exists():
    GUARD = Path.home() / '.agents/tools/gaming.py'
PROFILE = WORK / 'appdata/dio-file-manager/window.txt'


class Monitor(C.Structure):
    _fields_ = [('size', W.DWORD), ('bounds', W.RECT), ('work', W.RECT), ('flags', W.DWORD)]


def work_area(a):
    mi = Monitor()
    mi.size = C.sizeof(mi)
    assert U.GetMonitorInfoW(U.MonitorFromWindow(a.hwnd, 2), C.byref(mi))
    w = mi.work
    return [w.left, w.top, w.right, w.bottom]


@contextmanager
def window(name, theme='light', extra=()):
    a = App(name, WORK / 'fixture', theme=theme, extra=extra)
    try:
        assert desktop(a.tid) == desktop(K.GetCurrentThreadId())
        yield a
    finally:
        a.close(asynchronous=True)
        assert a.proc.returncode == 0, (name, a.proc.returncode)


def button(a, index):
    g = Geo(a)
    a.click(*g.mid(g.c['buttons'][index]))


def verify(a, expected, maximized=False):
    state = a.snap('restored-' + a.name)
    c = state['chrome']
    first = Path(str(a.base) + '.frames').read_text().splitlines()[0].split()
    print(a.name, 'window', c['window'], 'client', c['client'], 'maximized', c['maximized'],
          'first frame columns', first[4], flush=True)
    assert int(first[4]) == state['cols'], 'Grid changed width after the first frame'
    assert bool(U.IsZoomed(a.hwnd)) == bool(c['maximized']) == maximized
    if maximized:
        assert c['client'] == work_area(a), c
    else:
        assert c['window'] == expected and c['client'][1] == expected[1], c
    assert near(pixel(a, 100, 1), PANE[a.theme][0]) and near(pixel(a, int(350 * c['scale']), 1), PANE[a.theme][1])
    g = Geo(a)
    assert g.hit(a, *g.mid(c['buttons'][1])) == HTMAXBUTTON


def inside():
    own = desktop(K.GetCurrentThreadId())
    assert own.startswith('correct-hidden-'), own
    os.environ['DFM_TEST_WINPLACE'] = '1'
    PROFILE.unlink(missing_ok=True)
    with window('initial') as a:
        left, top, right, bottom = work_area(a)
        assert U.SetWindowPos(a.hwnd, None, left + 48, top + 44, min(964, right-left-140), min(612, bottom-top-140), 0x14)
        rect = a.state()['chrome']['window']
        print('initial', rect, flush=True)
        button(a, 2)
        assert a.proc.wait(timeout=5) == 0
    assert PROFILE.exists(), 'Closing did not save window.txt'
    with window('normal-light') as a:
        verify(a, rect)
        with window('cascade', 'dark') as second:
            verify(second, [v + 32 for v in rect])
            with window('cascade-again') as third:
                verify(third, [v + 64 for v in rect])
    with window('minimized') as a:
        button(a, 0)
        a.until('Minimize failed', lambda: U.IsIconic(a.hwnd))
        with window('beside-minimized') as second:
            verify(second, rect)
    with window('normal-dark', 'dark') as a:
        verify(a, rect)
        button(a, 1)
        a.until('Maximize failed', lambda: U.IsZoomed(a.hwnd))
    with window('maximized-light') as a:
        verify(a, rect, True)
        button(a, 0)
        a.until('Minimize failed', lambda: U.IsIconic(a.hwnd))
    with window('maximized-dark', 'dark') as a:
        verify(a, rect, True)
        button(a, 1)
        a.until('Wrong normal rectangle', lambda: a.state()['chrome']['window'] == rect)
        button(a, 1)
        a.until('Maximize failed', lambda: U.IsZoomed(a.hwnd))
    saved = PROFILE.read_bytes()
    with window('explicit', extra=('--size', '740x456')) as a:
        s = a.snap('explicit-size')
        assert not U.IsZoomed(a.hwnd) and (s['vw'], s['vh']) == (740, 456)
    subprocess.run([sys.executable, GUARD, 'check'], check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    shot = WORK / 'shot.png'
    subprocess.run([EXE, '--test-state', WORK / 'still', '--path', WORK / 'fixture', '--shot', shot],
                   env=dict(os.environ, APPDATA=str(WORK / 'appdata')), timeout=30, check=True,
                   creationflags=subprocess.CREATE_NO_WINDOW)
    del os.environ['DFM_TEST_WINPLACE']
    with window('default-test') as a:
        s = a.state()
        assert not U.IsZoomed(a.hwnd) and (s['vw'], s['vh']) == (1080, 720)
        with Image.open(shot) as im:
            scale = s['chrome']['scale']
            assert im.size == (int(1080 * scale), int(720 * scale)), im.size
    assert PROFILE.read_bytes() == saved
    os.environ['DFM_TEST_WINPLACE'] = '1'
    PROFILE.write_bytes(b'window-v1 1000000 1000000 740 456 1\n')
    with window('disconnected') as a:
        s = a.snap('fallback')
        x, y = s['chrome']['client'][:2]
        left, top, right, bottom = work_area(a)
        assert left <= x < right and top <= y < bottom and not U.IsZoomed(a.hwnd)
        assert (s['vw'], s['vh']) == (1080, 720)
    print('PASS normal, cascade, minimized, maximized, minimized from maximized, restore button, --size, --shot, --test-state, disconnected monitor', flush=True)


def main():
    for name in ('tmp', 'appdata', 'fixture'):
        (WORK / name).mkdir(parents=True, exist_ok=True)
    for name in ('Notes.txt', 'گزارش.txt'):
        (WORK / 'fixture' / name).touch()
    set_test_temp()
    if '--inside' in sys.argv:
        return inside()
    subprocess.run([sys.executable, GUARD, 'check'], check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    correct = Path.home() / '.agents/source/correct'
    if not (correct / 'hidden.py').is_file():
        correct = Path.home() / '.agents.retired-2026-12-18/source/correct'
    sys.path.insert(0, str(correct))
    from hidden import popen
    with (WORK / 'winplace.log').open('wb') as log:
        proc = popen([sys.executable, '-B', __file__, '--inside'], ROOT,
                     dict(os.environ, APPDATA=str(WORK / 'appdata')), b'', log, log)
        try:
            return proc.wait(timeout=180)
        finally:
            proc.close()


if __name__ == '__main__':
    raise SystemExit(main())
