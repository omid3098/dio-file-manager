"""Exercise the smoke drivers' file protocol without opening a window."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parent / 'use'))
import input_smoke as base
import persian_input_smoke as persian
from smoke_snapshot import clear_requests


class SmokeStateTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        self.app = base.App.__new__(base.App)
        self.app.base = self.work / 'case.1'
        self.app.hwnd = 1
        self.app.flaps = self.app.minimizations = 0
        self.app.is_minimized = Mock(return_value=False)
        self.app.proc = Mock()
        self.app.proc.poll.return_value = None

    def test_state_then_unlabeled_and_labeled_snap(self):
        marker = self.work / 'case.1.state'
        request = self.work / 'case.1.request'
        image = self.work / 'case.1.png'
        data = self.work / 'case.1.json'
        frame = dict(vw=1080, vh=720, minimizations=2, query='سلام')

        def respond(*args):
            self.assertNotEqual(marker.exists(), request.exists())
            self.assertFalse(image.exists())
            if request.exists():
                image.write_bytes(b'x' * 2048)
            data.write_text(json.dumps(frame), encoding='utf-8')
            (request if request.exists() else marker).unlink()

        for driver in (base, persian):
            app = self.app if driver is base else persian.App.__new__(persian.App)
            app.out, app.base, app.hwnd = self.work, self.app.base, 1
            with self.subTest(driver=driver.__name__), patch.object(driver, 'U') as user, patch.object(base, 'WORK', self.work):
                marker.touch()
                request.touch()
                clear_requests(app.base)
                self.assertFalse(marker.exists() or request.exists())
                image.write_bytes(b'stale')
                user.InvalidateRect.side_effect = respond
                self.assertEqual(app.state(), frame)
                self.assertFalse(image.exists())
                self.assertEqual(app.snap(), frame)
                self.assertTrue(image.exists())
                self.assertEqual(app.snap('shot'), frame)
                self.assertEqual((self.work / 'shot.png').read_bytes(), image.read_bytes())
        self.assertEqual(self.app.flaps, 2)
        self.assertEqual(json.loads((self.work / 'shot.json').read_text()), frame)

    def test_wait_ready_backs_off_without_requesting_pixels(self):
        app = self.app
        app._raw_snap = Mock(side_effect=[(dict(vw=800, vh=600, state=i), 0) for i in (0, 1)])
        with patch.object(base.time, 'sleep') as sleep:
            self.assertEqual(app.wait_ready()['state'], 1)
        self.assertGreater(sleep.call_args.args[0], 0)
        for call in app._raw_snap.call_args_list:
            self.assertEqual(call.kwargs, {'png': False})

    def test_zero_viewport_waits_for_a_rendered_restore(self):
        app = self.app
        restored = dict(vw=1080, vh=720, docked=True)
        app._raw_snap = Mock(side_effect=[
            (dict(vw=0, vh=720), 0), (restored, 128), (restored, 2048), (restored, 0),
        ])
        with patch.object(base.time, 'sleep'):
            self.assertEqual(app.state(), restored)
        self.assertEqual(app.flaps, 1)
        self.assertEqual([c.kwargs.get('png', True) for c in app._raw_snap.call_args_list],
                         [False, True, True, False])

    def test_invalid_snapshots_fail_after_bounded_retries(self):
        app = self.app
        app.wait_unminimized = Mock()
        for read, frame, size in ((app.state, dict(vw=800, vh=0), 0), (app.snap, dict(vw=800, vh=600), 128)):
            app._raw_snap = Mock(return_value=(frame, size))
            with self.assertRaisesRegex(AssertionError, 'Zero-size snapshot'):
                read()
            self.assertEqual(app._raw_snap.call_count, 5)


if __name__ == '__main__':
    unittest.main()
