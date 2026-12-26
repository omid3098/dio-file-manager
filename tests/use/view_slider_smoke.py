"""View Options stays put while the slider is held. Run on the private desktop."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
from unittest.mock import patch

sys.dont_write_bytecode = True
os.environ.setdefault('DFM_USE_WORK', str(Path(__file__).resolve().parents[2] / '.agent-work/use-checks/view-slider'))
import loading_smoke as loading

base = loading.base
WORK = base.WORK
SHOTS = Path(os.environ.get('DFM_SHOTS', WORK / 'shots'))
FOOTER = ('view_default_btn', 'view_reset_btn')


def trigger(s):
    return max((r for r in s['chrome']['nodrag'] if 46 < r[2] <= 72 and
                (r[1] > s['vh'] - 46 if s['narrow'] else r[1] < 46)), key=lambda r: r[0])


def open_options(a):
    x, y, w, h = trigger(a.state())
    a.click(x + w / 2, y + h / 2)
    time.sleep(.25)
    s = a.snap()
    assert s['popups'] == 1 and s['slider'][2] > 100, s['slider']
    return s


def pointer(a, track, value, msg):
    flaps = a.flaps
    x, y, w, h = track
    x += 9 + (w - 18) * value / 5 + .5 / (base.U.GetDpiForWindow(a.hwnd) / 96)
    p = a.point(x, y + h / 2)
    if msg == 0x201:
        a.msg(0x200, 0, p)
        time.sleep(.04)
    a.msg(msg, int(msg != 0x202), p)
    s = a.snap()
    if a.flaps != flaps:
        raise base.FlapInterrupted()
    return s


def picture(a, name):
    shutil.copyfile(str(a.base) + '.png', SHOTS / (name + '.png'))


def stable(before, samples, *, axis=1):
    rects = ('slider', 'view_mode') if axis == 1 else ('slider', 'trigger')
    def pos(s, key):
        return (trigger(s) if key == 'trigger' else s[key])[axis]
    delta = [round(max(abs(pos(s, k) - pos(before, k)) for s in samples), 2) for k in rects]
    assert max(delta) <= .5, dict(zip(rects, delta))
    for s in samples:
        assert all(s[k] == before[k] for k in (*FOOTER, 'view_own', 'view_diff_default')), s['zv']
    return delta


def loading_drag(folder, theme):
    with patch.dict(os.environ, DFM_TEST_LIST_DELAY_MS='15000'):
        a = loading.Slow('loading-' + theme, folder, theme=theme, extra=('--size', '1120x720', '--zoom', '0'))
    try:
        a.until('Details skeleton did not appear', lambda: (s := a.state())['state'] == 0 and s['skel'] > 0)
        s = open_options(a)
        assert s['content_w'] == 880 and s['zv'] == 0, (s['vw'], s['content_w'], s['zv'])
        track = s['slider']
        pointer(a, track, 0, 0x201)
        held = [pointer(a, track, .65, 0x200)]
        flaps = a.flaps
        first_frame = len(loading.frames(a))
        end = time.monotonic() + 1
        while time.monotonic() < end:
            held.append(a.snap())
        if a.flaps != flaps:
            raise base.FlapInterrupted()
        assert all(f['state'] == 0 and f['zoom'] == 1 for f in held), [f['zv'] for f in held]
        delta = stable(s, held, axis=0)
        frame_values = {float(f.split()[2]) for f in loading.frames(a)[first_frame:] if f[0].isdigit()}
        zv = sorted(frame_values | {f['zv'] for f in held})
        assert len(zv) == 1, zv
        picture(a, 'wide-' + theme + '-loading-list')
        pointer(a, track, .65, 0x202)
        print(f'{theme} loading: slider.x/trigger.x deltas {delta}, held zoom {zv}', flush=True)
    finally:
        a.close()


def footer_drag(folder, theme, width, height):
    a = base.App(f'{width}x{height}-{theme}', folder, 'saved', theme, extra=('--size', f'{width}x{height}'))
    try:
        s = open_options(a)
        assert (s['vw'], s['vh'], s['zv']) == (width, height, 3), (s['vw'], s['vh'], s['zv'])
        assert not any(s[k][2] for k in FOOTER)
        prefix = ('narrow-' if width == 600 else 'wide-') + theme
        captures = height >= 600
        if captures:
            picture(a, prefix + '-open')
        track = s['slider']
        pointer(a, track, 3, 0x201)
        held = [pointer(a, track, v, 0x200) for v in (3.3, 3.6, 3.9, 4.2)]
        delta = stable(s, held)
        assert abs(held[-1]['zv'] - 4.2) < .02, held[-1]['zv']
        if width == height == 600:
            picture(a, prefix + '-mid-drag')
        pointer(a, track, 4.2, 0x202)
        s = a.snap()
        assert s['view_own'] and s['view_diff_default'], s['zv']
        if captures:
            assert all(s[k][2] > 0 for k in FOOTER)
            gap = round(height - 46 - max(s[k][1] + s[k][3] for k in FOOTER), 2) if width == 600 else None
            assert gap is None or gap >= 6, gap
            picture(a, prefix + '-post-release')
        else:
            gap = None
            old_y = s['slider'][1]
            x, y, w, h = s['slider']
            a.msg(0x200, 0, a.point(x + w / 2, y + h / 2))
            a.msg(0x20A, (-120 & 0xFFFF) << 16)
            time.sleep(.25)
            s = a.state()
            assert s['slider'][1] < old_y, (old_y, s['slider'][1])
            print(f'{a.name}: scrolled slider {old_y - s["slider"][1]:.2f} px before crossing', flush=True)
        track = s['slider']
        pointer(a, track, 4.2, 0x201)
        held = [pointer(a, track, v, 0x200) for v in (3.02, 3, 2.98, 3, 3.02, 3)]
        crossing = stable(s, held)
        near = held[-1]['zv']
        assert abs(near - 3) < .005, near
        if width == height == 600:
            picture(a, prefix + '-cross-default')
        pointer(a, track, 3, 0x202)
        s = a.state()
        assert not s['view_own'] and not s['view_diff_default'] and not any(s[k][2] for k in FOOTER), s['zv']
        print(f'{a.name}: first/crossing y deltas {delta}/{crossing}, bottom gap {gap}, crossing zoom {[f["zv"] for f in held]}', flush=True)
        if width == height == 600:
            track = s['slider']
            pointer(a, track, 3, 0x201)
            before = pointer(a, track, 2.6, 0x200)
            assert abs(before['zv'] - 2.6) < .02, before['zv']
            flaps = a.flaps
            c = before['chrome']
            left, top, right, bottom = c['window']
            assert base.U.SetWindowPos(a.hwnd, None, 0, 0, right - left + round(20 * c['scale']), bottom - top, 0x16)
            a.until('620 px viewport did not settle', lambda: a.state()['vw'] == 620)
            after = a.state()
            if a.flaps != flaps:
                raise base.FlapInterrupted()
            dz = round(abs(after['zv'] - before['zv']), 4)
            assert abs(after['slider'][0] - before['slider'][0]) >= 10 and dz <= .0005, dz
            live = [pointer(a, track, v, 0x200)['zv'] for v in (2.4, 2.2, 2.0)]
            assert live[0] > live[1] > live[2] and abs(live[2] - 2) < .02, live
            pointer(a, track, 2, 0x202)
            s = a.state()
            assert all(s[k][2] > 0 for k in FOOTER)
            a.restart()
            saved = a.state()['zv']
            assert abs(saved - live[-1]) <= .0005, (saved, live[-1])
            print(f'{theme} resize: stationary zoom delta {dz}, moving zoom {live}, persisted {saved}', flush=True)
    finally:
        a.close()


def exits(folder, other):
    a = base.App('exit-paths', folder, 'saved')
    try:
        a.path(other)
        a.path(folder)
        track = open_options(a)['slider']
        pointer(a, track, 3, 0x201)
        escaped = pointer(a, track, 4, 0x200)['zv']
        a.key(27)
        assert not a.state()['popups'] and a.state()['view_own']
        a.key(0xA6)  # Browser Back while the mouse is still held.
        assert a.wait_ready()['path'] == str(other) and a.state()['zv'] == 3
        a.key(0xA7)
        assert a.wait_ready()['path'] == str(folder) and a.state()['zv'] == escaped
        pointer(a, track, 4, 0x202)
        track = open_options(a)['slider']
        click_down = pointer(a, track, 3, 0x201)
        clicked = click_down['zv']
        assert abs(clicked - 3) < .005 and click_down['view_own']
        click_up = pointer(a, track, 3, 0x202)
        assert click_up['zv'] == clicked and not click_up['view_own']
        a.key(39)
        key_zoom = a.state()['zv']
        assert abs(key_zoom - clicked - .05) < .0005
        a.restart()
        assert abs(a.state()['zv'] - key_zoom) <= .0005
        track = open_options(a)['slider']
        pointer(a, track, key_zoom, 0x201)
        focus_loss = pointer(a, track, 3, 0x200)['zv']
        assert abs(focus_loss - 3) < .005 and a.state()['view_own']
        a.msg(0x8)  # WM_KILLFOCUS releases capture in CUI.
        assert not a.state()['view_own']
        a.key(27)
        a.path(other)
        a.path(folder)
        assert a.state()['zv'] == 3
        track = open_options(a)['slider']
        pointer(a, track, focus_loss, 0x201)
        shutdown = pointer(a, track, 3.8, 0x200)['zv']
        a.restart()
        assert abs(a.state()['zv'] - shutdown) <= .0005
        print(f'exits: Escape/navigation {escaped}, click {clicked}, Right {key_zoom}, focus loss {focus_loss}, shutdown {shutdown}', flush=True)
    finally:
        a.close()


def reload_drag(folder, other):
    a = base.App('reload-drag', folder, 'saved', extra=('--size', '1120x720'))
    try:
        before = open_options(a)
        track = before['slider']
        pointer(a, track, 3, 0x201)
        held = pointer(a, track, 4, 0x200)
        flaps = a.flaps
        a.key(0x74)  # F5
        a.until('F5 did not reload the folder', lambda: (s := a.state())['loads'] > held['loads'] and s['state'] == 1)
        reloaded = a.state()
        if a.flaps != flaps:
            raise base.FlapInterrupted()
        assert reloaded['popups'] == 1 and reloaded['path'] == str(folder), reloaded['popups']
        moved = pointer(a, track, 4.5, 0x200)
        delta = stable(before, [held, reloaded, moved])
        assert reloaded['zv'] == held['zv'] and abs(moved['zv'] - 4.5) < .02, (held['zv'], reloaded['zv'], moved['zv'])
        released = pointer(a, track, 4.5, 0x202)
        assert released['view_own'] and released['view_diff_default']
        a.restart()
        saved = a.state()['zv']
        assert abs(saved - moved['zv']) <= .0005, (saved, moved['zv'])

        a.path(other)
        a.path(folder)
        track = open_options(a)['slider']
        pointer(a, track, saved, 0x201)
        outgoing = pointer(a, track, 3.5, 0x200)['zv']
        a.key(0xA6)  # The first Back closes View Options. The next one changes folders.
        assert not a.state()['popups'] and a.state()['path'] == str(folder)
        a.key(0xA6)
        destination = a.wait_ready()
        assert destination['path'] == str(other) and destination['zv'] == 3 and not destination['popups']
        pointer(a, track, 3.5, 0x202)
        a.key(0xA7)
        returned = a.wait_ready()
        assert returned['path'] == str(folder) and returned['zv'] == outgoing, returned['zv']
        print(f'A1: reloads +{reloaded["loads"] - held["loads"]}, slider/mode y deltas {delta}, '
              f'zoom {held["zv"]} -> {reloaded["zv"]} -> {moved["zv"]}, saved {saved}, '
              f'navigation {outgoing} -> {destination["zv"]} -> {returned["zv"]}', flush=True)
    finally:
        a.close()


def keyless_drag(folder):
    cfg = WORK / 'appdata' / 'dio-file-manager'

    def saved_views():
        return {p.name: (p.stat().st_mtime_ns, p.read_bytes()) for p in
                (cfg / 'view.txt', cfg / 'folder-views.txt') if p.exists()}

    saved = saved_views()
    with patch.dict(os.environ, DFM_TEST_FRESH_ONLY=str(folder)):
        a = base.App('keyless-drag', folder, 'saved', extra=('--loc', 'fresh', '--size', '1120x720'))
    try:
        a.until('Just Made did not start watching', lambda: a.state()['fresh_running'])
        before = open_options(a)
        assert before['loc'] == 5 and not before['view_own'] and not before['view_diff_default']
        track = before['slider']
        pointer(a, track, before['zv'], 0x201)
        held = pointer(a, track, 3.8, 0x200)
        flaps = a.flaps
        (folder / 'arrival.txt').write_text('new file', encoding='utf-8')
        a.until('Just Made did not reload for the new file',
                lambda: (s := a.state())['loads'] > held['loads'] and s['state'] == 1 and s['count'] == 1, 12)
        reloaded = a.state()
        if a.flaps != flaps:
            raise base.FlapInterrupted()
        assert reloaded['popups'] == 1 and reloaded['loc'] == 5, reloaded['popups']
        moved = pointer(a, track, 4.5, 0x200)
        delta = stable(before, [held, reloaded, moved])
        assert reloaded['zv'] == held['zv'] and abs(moved['zv'] - 4.5) < .02, (held['zv'], reloaded['zv'], moved['zv'])
        released = pointer(a, track, 4.5, 0x202)
        assert released['popups'] == 1 and not released['view_own'] and not released['view_diff_default']
        a.key(27)
        x, y, w, h = next(row['r'] for row in a.state()['sbrows'] if row['key'] == 'other')
        a.click(x + w / 2, y + h / 2)
        before = open_options(a)
        assert before['loc'] == 4 and not before['view_own'] and not before['view_diff_default']
        track = before['slider']
        pointer(a, track, before['zv'], 0x201)
        other = pointer(a, track, 2.8, 0x200)
        other_delta = stable(before, [other])
        assert abs(other['zv'] - 2.8) < .02, other['zv']
        released = pointer(a, track, 2.8, 0x202)
        assert released['popups'] == 1 and not released['view_own'] and not released['view_diff_default']
    finally:
        a.close()
    assert saved_views() == saved, 'A location without a saved view wrote view settings'
    print(f'S1: Just Made reloads +{reloaded["loads"] - held["loads"]}, slider/mode y deltas {delta}, '
          f'zoom {held["zv"]} -> {reloaded["zv"]} -> {moved["zv"]}, Other Locations y deltas {other_delta}, '
          f'zoom {before["zv"]} -> {other["zv"]}, 0 view settings writes', flush=True)


def inside():
    SHOTS.mkdir(parents=True, exist_ok=True)
    fixtures = WORK / 'fixtures' / str(time.time_ns())
    def fixture(name):
        folder = fixtures / name
        folder.mkdir(parents=True, exist_ok=True)
        for i in range(24):
            (folder / f'File {i + 1:02}.txt').touch()
        return folder

    def check(name, run, *args):
        for attempt in range(3):
            try:
                run(fixture(name if not attempt else f'{name}-retry-{attempt}'), *args)
                print(f'{name}: PASS', flush=True)
                return
            except base.FlapInterrupted:
                print(f'{name}: Windows interrupted capture on attempt {attempt + 1}', flush=True)
                if attempt == 2:
                    raise

    for theme in ('dark', 'light'):
        check('loading-' + theme, loading_drag, theme)
        for width, height in ((600, 600), (1120, 720)):
            check(f'{width}x{height}-{theme}', footer_drag, theme, width, height)
    for width, height in ((1120, 460), (600, 480)):
        check(f'{width}x{height}', footer_drag, 'dark', width, height)
    check('exit', exits, fixture('other'))
    check('reload-drag', reload_drag, fixture('reload-other'))
    check('keyless-drag', keyless_drag)


def main():
    if '--inside' in sys.argv:
        return inside()
    for name in ('tmp', 'appdata'):
        (WORK / name).mkdir(parents=True, exist_ok=True)
    base.set_test_temp()
    subprocess.run([sys.executable, r'C:\Users\Omid\.agents\tools\gaming.py', 'check'],
                   check=True, creationflags=subprocess.CREATE_NO_WINDOW)
    sys.path.insert(0, r'C:\Users\Omid\.agents\source\correct')
    from hidden import popen
    with (WORK / 'slider.log').open('wb') as out, (WORK / 'slider.err').open('wb') as err:
        run = popen([sys.executable, str(Path(__file__).resolve()), '--inside'], base.ROOT, dict(os.environ), b'', out, err)
        try:
            return run.wait(timeout=120)
        finally:
            run.close()


if __name__ == '__main__':
    raise SystemExit(main())
