"""Terminal targets and drive menus, on a private desktop with simulated removable media."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import uuid

if '--standin' in sys.argv:
    marker = Path(sys.argv[2])
    tmp = marker.with_suffix('.tmp')
    tmp.write_text(json.dumps([os.getcwd(), sys.argv[3:]]), encoding='utf-8')
    tmp.replace(marker)
    raise SystemExit(0)

from input_smoke import App, ROOT, WORK, K, U, desktop, preserved_clipboard, set_test_temp
from actions_smoke import clipboard_state, close_native, native_window
from shellmenu_smoke import highlight, more, snap
from shortcut_smoke import make_links
from sidebar_smoke import centre, rows

SHOTS = Path(os.environ.get('DFM_DRIVE_SHOTS', WORK / 'captures'))
FOLDER = WORK / 'Projects'
CHILD = FOLDER / 'Sample folder'
PERSIAN = CHILD / 'پوشه نمونه'
MARKER = WORK / 'launch.json'
HOLD = WORK / 'eject.hold'
EJECT = WORK / 'ejected.txt'
TERMINAL = 'Open in Terminal'
USB = WORK.drive[0].upper() if WORK.drive.upper() != 'C:' else 'Z'


def shot(a, name):
    time.sleep(.25)
    a.snap()
    shutil.copyfile(str(a.base) + '.png', SHOTS / f'{name}-{a.theme}.png')


def labels(a, level=0):
    return [r['label'] for r in snap(a)[level]['rows']]


def click(a, label):
    row = next(r for r in snap(a)[0]['rows'] if r['label'] == label)
    assert not row['flags'] & 2, row
    a.click(*centre(row))


def launched(a, path, command=None):
    a.until('Missing stand-in launch', MARKER.exists)
    cwd, args = json.loads(MARKER.read_text(encoding='utf-8'))
    MARKER.unlink()
    assert Path(cwd) == path, (cwd, path)
    if command:
        assert args == [command], args
    else:
        assert args[0] == '-d' and Path(args[1]) == path, args
    print('PASS launch', cwd, args, flush=True)


def items(a):
    a.rclick(*a.cell_xy(0))
    assert labels(a).count(TERMINAL) == 1, labels(a)
    menu = snap(a)[0]
    _, y, _, h = menu['rows'][-1]['r']
    assert y + h <= sum(menu['view'][1::2]) + 1, 'Properties does not fit'
    shot(a, 'folder')
    click(a, TERMINAL)
    launched(a, CHILD)
    a.rclick(*a.cell_xy(1))
    assert TERMINAL not in labels(a)
    a.key(27)
    a.key(ord('A'), (17,))
    a.rclick(*a.cell_xy(0))
    assert len(a.state()['selection']) == 2 and TERMINAL not in labels(a)
    a.key(27)
    a.click(800, 500)


def shortcuts(a):
    def command(text, exe, folder):
        start = a.state()['loads']
        state = a.path(text)  # Ctrl+L, WM_CHAR, Enter
        assert not MARKER.exists(), 'Window blocked on the delayed launch'
        assert not state['typing'] and not state['toast_rect'][2], state['toast_rect']
        launched(a, folder, exe)
        s = a.state()
        assert s['loads'] == start and Path(s['path']) == folder and not s['toast_rect'][2]

    pwsh = shutil.which('pwsh.exe') or (Path(os.environ['ProgramFiles']) / 'PowerShell/7/pwsh.exe').is_file()
    ps = 'pwsh.exe' if pwsh else 'powershell.exe'
    for text, exe in [('cmd', 'cmd.exe'), (' Pws ', ps), ('powershell', ps), ('PWSH', ps)]:
        command(text, exe, FOLDER)
    assert Path(a.path(CHILD)['path']) == CHILD
    a.rclick(*a.cell_xy(a.state()['names'].index(PERSIAN.name)))
    assert a.state()['selection'] == [PERSIAN.name]
    shot(a, 'persian-folder')
    click(a, TERMINAL)
    launched(a, PERSIAN)
    assert Path(a.path(PERSIAN)['path']) == PERSIAN
    command('cmd', 'cmd.exe', PERSIAN)
    command('pws', ps, PERSIAN)
    assert Path(a.path(FOLDER)['path']) == FOLDER
    print('PASS shortcuts including Persian folder, no navigation or toast, ordinary path navigation', flush=True)


def excluded_folders():
    folder = WORK / 'exclusions'
    folder.mkdir(exist_ok=True)
    target = folder / ('menu-' + uuid.uuid4().hex)
    os.environ['DFM_TEST_FRESH_ONLY'] = str(folder)
    a = App('just-made', folder, extra=('--loc', 'fresh'))
    try:
        a.until('Just Made watcher did not start', lambda: a.state()['fresh_running'])
        target.mkdir()
        (target / 'sample.txt').write_text('fixture')
        a.until('Just Made group missing', lambda: any(Path(g[0]) == target for g in a.state()['fresh']), 15)
        s = a.state()
        index = next(i for i, g in enumerate(s['fresh']) if Path(g[0]) == target)
        x, y, _, h = s['row']
        a.rclick(x + 100, y + (index + .5) * h)
        menu = labels(a)
        assert 'Open Folder' in menu and TERMINAL not in menu, menu
        print('PASS Just Made folder excludes terminal', flush=True)
    finally:
        a.close()

    a = App('trash', folder)
    try:
        a.rclick(*a.cell_xy(a.state()['names'].index(target.name)))
        assert a.state()['selection'] == [target.name]
        click(a, 'Move to Trash')
        a.until('Fixture was not trashed', lambda: not target.exists() and not a.state()['act'] & 2, 12)
        a.click(*centre(rows(a)['trash']))
        count = a.wait_ready()['count']
        a.key(36)
        for _ in range(count):
            if a.state()['selection'] == [target.name]:
                break
            a.key(39)
        else:
            raise AssertionError('Own Trash fixture missing')
        a.rclick(*a.cell_xy(a.state()['cursor']))
        assert a.state()['selection'] == [target.name]
        menu = labels(a)
        assert 'Restore' in menu and TERMINAL not in menu, menu
        click(a, 'Restore')
        a.until('Fixture was not restored', target.exists, 15)
        assert (target / 'sample.txt').read_text() == 'fixture'
        print('PASS Trash folder excludes terminal and restores intact', flush=True)
    finally:
        a.close()


def virtual_items(a):
    a.cell(0)
    a.rclick(*a.cell_xy(0))
    a.menu_choose('Star')
    a.key(ord('F'), (17,))
    for ch in 'Sample':
        a.msg(0x102, ord(ch))
    a.until('No search result', lambda: a.state()['searching'] and a.state()['names'] == [CHILD.name], 12)
    for key in ('search', 'starred', 'recent'):
        if key != 'search':
            a.click(*centre(rows(a)[key]))
            assert a.wait_ready()['names'] == [CHILD.name]
        a.rclick(*a.cell_xy(0))
        assert TERMINAL in labels(a), (key, labels(a))
        click(a, TERMINAL)
        launched(a, CHILD)
    print('PASS Search, Starred and Recent folder targets', flush=True)


def drive(a, sidebar, letter='C', hidden=False):
    if sidebar:
        key = 'drive:' + letter
        if a.state()['narrow']:
            # Hiding a drive changes the scroll limit. Wait until the drawer stops moving.
            def settled():
                rect = rows(a)[key]['r']
                time.sleep(.12)
                return rows(a)[key]['r'] == rect
            a.until('Drive row still moving', settled)
        x, y, w, h = rows(a)[key]['r']
        point = (x + w - 12, y + h / 2)
    else:
        assert a.state()['loc'] == 4
        point = (90 if a.state()['narrow'] else 625, 117 if letter == 'C' else 189)
    a.rclick(*point)
    expected = ['Open', TERMINAL] + (['Eject'] if letter == USB else []) + ['Copy Path', 'More Options', 'Properties']
    if sidebar:
        expected.append('Remove from Sidebar')
        if hidden:
            expected.append('Show Hidden Places')
    assert labels(a) == expected, (point, labels(a))


def shell_menu(a, name=None, target='C:\\'):
    more(a)
    native = labels(a, 1)
    assert native and 'No options available' not in native, native
    assert not set(native).intersection(['Open', TERMINAL, 'Eject', 'Copy as path', 'Properties']), native
    print('PASS', target, 'More Options', native, flush=True)
    if name:
        shot(a, name)
    a.key(27)
    a.key(27)


def drive_actions(a, sidebar):
    if not sidebar:
        a.click(*centre(rows(a)['other']))
    drive(a, sidebar)
    shell_menu(a, None if sidebar else 'other')
    drive(a, sidebar)
    click(a, TERMINAL)
    launched(a, Path('C:/'))
    with preserved_clipboard(a.hwnd):
        drive(a, sidebar)
        click(a, 'Copy Path')
        assert clipboard_state(a.hwnd)[0] == 'C:\\'
    drive(a, sidebar)
    click(a, 'Properties')
    h, title, _ = native_window(a, lambda r: r[2] == '#32770' and 'C:' in r[1])
    close_native(a, h)
    print('PASS properties', title, flush=True)
    drive(a, sidebar)
    click(a, 'Open')
    assert a.wait_ready()['path'] == 'C:\\'
    if sidebar:
        a.path(FOLDER)
        drive(a, True)
        click(a, 'Remove from Sidebar')
        assert 'drive:C' not in rows(a)
        drive(a, True, USB, hidden=True)
        click(a, 'Show Hidden Places')
        assert 'drive:C' in rows(a)
    else:
        a.click(*centre(rows(a)['other']))
    print('PASS drive actions', 'sidebar' if sidebar else 'Other Locations', flush=True)


def eject(a, sidebar):
    EJECT.unlink(missing_ok=True)
    HOLD.touch()
    try:
        drive(a, sidebar, USB)
        click(a, 'Eject')
        if sidebar and WORK.drive.upper() != 'C:':
            a.until('Watch still open', lambda: not a.state()['watch'])
        drive(a, sidebar, USB)
        assert next(r for r in snap(a)[0]['rows'] if r['label'] == 'Eject')['flags'] & 2
        # Completion must dismiss the menu if the drive disappears under it.
    finally:
        HOLD.unlink(missing_ok=True)
    a.until('Drive still listed', lambda: len(a.state()['drives']) == 1)
    assert not a.state()['ctx']
    assert EJECT.read_text().splitlines() == [USB + ':\\']
    assert a.state()['drives'][0]['root'] == 'C:\\'
    print('PASS held/disabled eject and removal', sidebar, flush=True)


def drawer(a):
    a.click(26, 23)
    a.until('Drawer closed', lambda: a.state()['overlay'])
    time.sleep(.3)
    for _ in range(12):
        if centre(rows(a)['other'])[1] < a.state()['version_rect'][1]:
            return
        a.msg(0x200, 0, a.point(100, 150))
        a.msg(0x20A, (0x10000 - 120) << 16)
        time.sleep(.12)
    raise AssertionError('Cannot reach the drives in the drawer')


def check_recovery(a):
    s = a.state()
    remaining = {k: s[k] for k in ('overlay', 'ctx', 'popups', 'shell_session') if s[k]}
    assert not remaining, remaining
    for key in ('L', 'F'):
        a.key(ord(key), (17,))
        s = a.state()
        assert s['typing'] and bool(s['search']) == (key == 'F'), key
        a.key(27)


def widen_drawer(a):
    drawer(a)
    drive(a, True)
    more(a)
    assert a.state()['shell_session']
    shot(a, 'drawer-menu')
    dpi = U.GetDpiForWindow(a.hwnd) / 96
    assert U.SetWindowPos(a.hwnd, None, 0, 0, round(900 * dpi), round(800 * dpi), 0x16)
    a.until('Sidebar did not dock', lambda: a.state()['docked'])
    check_recovery(a)
    a.rclick(*a.cell_xy(0))
    assert TERMINAL in labels(a)
    shot(a, 'wide-after-drawer')
    print('PASS drawer menu and cascade dismissed on widening, Ctrl+L, Ctrl+F and content menu', flush=True)


def leave_other(a):
    a.click(*centre(rows(a)['other']))
    drive(a, False)
    assert a.state()['shell_session']
    highlight(a, 'More Options')
    # WM_DFM_TEST_FIRST_CLICK queues both button messages together on the child's first frame.
    a.msg(0x801B, 0, a.point(*centre(rows(a)['drive:C'])))
    a.key(39)
    a.until('Sidebar click did not navigate', lambda: a.state()['loc'] == 0)
    assert a.wait_ready()['path'] == 'C:\\'
    check_recovery(a)
    drive(a, True)
    shot(a, 'sidebar-after-other')
    print('PASS drive menu and cascade dismissed on single-frame navigation, Ctrl+L, Ctrl+F and sidebar menu', flush=True)


def inside():
    assert desktop(K.GetCurrentThreadId()).startswith('correct-hidden-')
    os.environ.pop('DFM_TEST_SHELL_MENU', None)
    drives = WORK / 'drives.txt'
    drives.write_text(f'C 3 Local Disk|512000000000|173000000000\n{USB} 2 USB Drive|64000000000|44000000000\n')
    os.environ.update(DFM_TEST_DRIVES=str(drives), DFM_TEST_EJECT_LOG=str(EJECT), DFM_TEST_EJECT_HOLD=str(HOLD),
                      DFM_TEST_RECENT=str(WORK / 'recent'), DFM_TEST_TERMINAL_DELAY_MS='800',
                      DFM_TEST_TERMINAL=subprocess.list2cmdline([sys.executable, '-B', str(Path(__file__).resolve()), '--standin', str(MARKER)]))
    make_links([(WORK / 'recent' / 'sample.lnk', CHILD)])
    settings = WORK / 'appdata/dio-file-manager/sidebar.txt'
    settings.parent.mkdir(exist_ok=True)
    MARKER.unlink(missing_ok=True)
    settings.unlink(missing_ok=True)
    excluded_folders()
    for check, size in ((widen_drawer, '682x800'), (leave_other, '1280x800')):
        a = App(check.__name__, FOLDER, extra=('--size', size))
        try:
            check(a)
        finally:
            a.close()
    for theme in ('light', 'dark'):
        (settings.parent / 'starred.txt').unlink(missing_ok=True)
        settings.unlink(missing_ok=True)
        a = App(theme, FOLDER, theme=theme, extra=('--size', '1280x800'))
        try:
            assert desktop(a.tid) == desktop(K.GetCurrentThreadId())
            if theme == 'light':
                shortcuts(a)
                a.rclick(*a.cell_xy(0))
                assert a.state()['selection'] == [CHILD.name]
                shell_menu(a, target=CHILD)
            items(a)
            drive(a, True, USB)
            shot(a, 'sidebar')
            shell_menu(a, target=USB + ':\\')
            if theme == 'light':
                drive_actions(a, True)
                virtual_items(a)
                drive_actions(a, False)
                drive(a, False, USB)
                shell_menu(a, target=USB + ':\\')
                eject(a, False)
            else:
                eject(a, True)
                a.until('Eject notification did not clear', lambda: not a.state()['toast_rect'][2], 10)
                a.click(*centre(rows(a)['other']))
                drive(a, False)
                shell_menu(a, 'other')
        finally:
            a.close()
        a = App(theme + '-small', FOLDER, theme=theme, extra=('--size', '360x280'))
        try:
            a.rclick(*a.cell_xy(0))
            assert TERMINAL in labels(a)
            shot(a, 'folder-small')
            a.key(27)
            drawer(a)
            drive(a, True, USB)
            shot(a, 'sidebar-small')
            a.key(27)
            # A clamped popup can place More Options directly under the original right click.
            drive(a, True)
            click(a, 'Remove from Sidebar')
            a.until('Drive still in drawer', lambda: 'drive:C' not in rows(a))
            drive(a, True, USB, hidden=True)
            time.sleep(.45)
            assert len(snap(a)) == 1, 'Stationary right click opened a submenu'
            a.menu_choose('Show Hidden Places')
            a.until('Drive not restored in drawer', lambda: 'drive:C' in rows(a))
            drive(a, True, USB)
            time.sleep(.45)
            assert len(snap(a)) == 1, 'Restoring the drive left More Options over the drawer'
            a.key(27)
            drive(a, True)
            click(a, 'Open')
            assert a.wait_ready()['path'] == 'C:\\' and not a.state()['overlay']
            drawer(a)
            a.click(*centre(rows(a)['other']))
            drive(a, False)
            shell_menu(a, 'other-small')
            eject(a, False)
        finally:
            a.close()
        print('PASS', theme, '1280x800 and 360x280', flush=True)
    a = App('drawer-eject', FOLDER, extra=('--size', '360x280'))
    try:
        drawer(a)
        eject(a, True)
    finally:
        a.close()
    os.environ['DFM_TEST_TERMINAL'] = str(WORK / 'missing-terminal.exe')
    a = App('failure', FOLDER)
    try:
        assert not a.path('pws')['toast_rect'][2]
        a.until('Missing delayed launch error toast', lambda: a.state()['toast_rect'][2])
        assert Path(a.state()['path']) == FOLDER and not MARKER.exists()
        print('PASS failed PowerShell launch reports asynchronously', flush=True)
    finally:
        a.close()


def main():
    for folder in (PERSIAN, WORK / 'recent', WORK / 'tmp', WORK / 'appdata', SHOTS):
        folder.mkdir(parents=True, exist_ok=True)
    (FOLDER / 'Notes.txt').touch()
    set_test_temp()
    if '--inside' in sys.argv:
        return inside()
    gaming = Path.home() / '.dio-kit/personal/tools/gaming.py'
    if not gaming.is_file():
        gaming = Path.home() / '.agents/tools/gaming.py'
    subprocess.run([sys.executable, gaming, 'check'], check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    correct = Path.home() / '.agents/source/correct'
    if not (correct / 'hidden.py').is_file():
        correct = Path.home() / '.agents.retired-2026-12-18/source/correct'
    sys.path.insert(0, str(correct))
    from hidden import popen
    with (WORK / 'terminal-drives.log').open('wb') as log:
        proc = popen([sys.executable, '-B', __file__, '--inside'], ROOT, dict(os.environ, APPDATA=str(WORK / 'appdata')), b'', log, log)
        try:
            return proc.wait(timeout=300)
        finally:
            proc.close()


if __name__ == '__main__':
    raise SystemExit(main())
