"""Exercise the start folder with real menus and fresh processes on a private desktop."""
from contextlib import contextmanager
import os
from pathlib import Path
import stat
import subprocess
import sys
import time

from PIL import Image

os.environ.setdefault('DFM_USE_WORK', str(Path(__file__).resolve().parents[2] / '.agent-work/use-checks/start_folder'))
import input_smoke as base

WORK = base.WORK
SAVED = WORK / 'appdata/dio-file-manager/start.txt'


@contextmanager
def window(name, path=None, *args, theme='light'):
    app = base.App(name, path, theme=theme, extra=args)
    try:
        assert base.desktop(app.tid) == base.desktop(base.K.GetCurrentThreadId())
        yield app
    finally:
        app.close(asynchronous=True)
        assert app.proc.returncode == 0


def click(app, rect):
    x, y, w, h = rect
    assert w > 0 and h > 0, rect
    app.click(x + w / 2, y + h / 2)


def menu(app, label, checked):
    click(app, app.state()['menu_button'])
    app.until('Main Menu did not open', lambda: app.state()['popups'])
    time.sleep(.25)
    s = app.snap(label)
    rows = s['menu_rows']
    if checked is None:
        assert len(rows) == base.FOLDER_MENU_ROWS - 1, rows
        app.key(27)
        return
    assert len(rows) == base.FOLDER_MENU_ROWS, rows
    assert rows[-2] == s['dfm_item']
    # Read the actual check glyph in the trailing icon slot, clear of the label and scrollbar.
    x, y, w, h = rows[-3]
    scale = s['chrome']['scale']
    box = tuple(round(v * scale) for v in (x + w - 26, y + 6, x + w - 10, y + h - 6))
    with Image.open(WORK / (label + '.png')) as im:
        low, high = im.crop(box).convert('L').getextrema()
    assert (high - low > 80) == checked, (label, checked, low, high)
    return rows[-3]


def inside():
    assert base.desktop(base.K.GetCurrentThreadId()).startswith('correct-hidden-')
    SAVED.unlink(missing_ok=True)
    target = WORK / 'fixture' / ('long-name-' * 14) / ('folder-' * 12) / 'پوشه کار ۱۲۳'
    target.mkdir(parents=True, exist_ok=True)
    assert len(str(target)) > 260
    other = WORK / 'fixture'
    with window('first') as a:
        home = Path(a.state()['path'])
        assert home == Path.home()
    with window('one', target) as a, window('two', target, theme='dark') as b:
        menu(b, 'before-dark', False)
        b.key(27)
        click(a, menu(a, 'before-light', False))
        assert SAVED.read_text(encoding='utf-8') == str(target)
        menu(b, 'checked-dark', True)
        b.key(27)
        menu(a, 'checked-light', True)
        a.key(27)
    with window('reopen') as a:
        assert Path(a.state()['path']) == target
    for name, args in [('path', ('--path', str(other))), ('shell', (str(other),)),
                       ('explicit-home', ('--loc', 'folder')), ('invalid-path', ('--path', str(other / 'absent')))]:
        with window(name, None, *args) as a:
            assert Path(a.state()['path']) == (other if name in ('path', 'shell') else home), name
    with window('place', None, '--loc', 'starred') as a:
        assert a.state()['loc'] == 2
        menu(a, 'place-menu', None)
    with window('shell-place', None, 'shell:MyComputerFolder') as a:
        assert a.state()['loc'] == 4
    with window('search', other) as a:
        a.key(ord('F'), (17,))
        a.msg(0x102, ord('z'))
        a.until('Search did not start', lambda: a.state()['searching'])
        menu(a, 'search-menu', None)
    print('PASS long Persian path, two windows, default, explicit path and place, shell, search', flush=True)
    target.rmdir()
    with window('missing') as a:
        assert Path(a.state()['path']) == home
        assert SAVED.read_text(encoding='utf-8') == str(target)
    target.mkdir()
    with window('reset') as a, window('observer') as b:
        menu(b, 'before-reset', True)
        b.key(27)
        SAVED.chmod(stat.S_IREAD)
        try:
            click(a, menu(a, 'locked', True))
            a.until('Failed save did not show a toast', lambda: a.state()['toast_rect'][3] > 0)
            time.sleep(.3)
            a.snap('save-error')
            assert SAVED.read_text(encoding='utf-8') == str(target)
        finally:
            SAVED.chmod(stat.S_IWRITE)
        click(a, menu(a, 'reset-menu', True))
        assert not SAVED.exists() or not SAVED.read_bytes()
        menu(b, 'after-reset', False)
    with window('home') as a:
        assert Path(a.state()['path']) == home
    print('PASS missing folder, failed save, clear, checkmark refresh, Home', flush=True)


def main():
    for d in ('tmp', 'appdata', 'local'):
        (WORK / d).mkdir(parents=True, exist_ok=True)
    base.set_test_temp()
    if '--inside' in sys.argv:
        return inside()
    guard = Path.home() / '.dio-kit/personal/tools/gaming.py'
    subprocess.run([sys.executable, guard, 'check'], check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    correct = Path.home() / '.agents/source/correct'
    if not (correct / 'hidden.py').is_file():
        correct = Path.home() / '.agents.retired-2026-12-18/source/correct'
    sys.path.insert(0, str(correct))
    from hidden import popen
    env = dict(os.environ, APPDATA=str(WORK / 'appdata'), LOCALAPPDATA=str(WORK / 'local'),
               DFM_TEST_LOCAL=str(WORK / 'local'), DFM_TEST_REGROOT=rf'Software\DioFmTest\start-{os.getpid()}')
    with (WORK / 'start-folder.log').open('wb') as log:
        proc = popen([sys.executable, '-B', __file__, '--inside'], base.ROOT, env, b'', log, log)
        try:
            return proc.wait(timeout=180)
        finally:
            proc.close()


if __name__ == '__main__':
    raise SystemExit(main())
