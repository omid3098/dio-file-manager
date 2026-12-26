"""File handshake with the app's post-frame test_snapshot hook."""
import json
from pathlib import Path
import time


def clear_requests(base):
    for suffix in ('.request', '.state'):
        Path(str(base) + suffix).unlink(missing_ok=True)


def read_snapshot(user, hwnd, base, *, png):
    # Never let a pixel assertion pick up an earlier frame.
    Path(str(base) + '.png').unlink(missing_ok=True)
    request = Path(str(base) + ('.request' if png else '.state'))
    request.touch()
    deadline = time.monotonic() + 5
    wake = 0
    while request.exists() and time.monotonic() < deadline:
        now = time.monotonic()
        if now >= wake:
            user.InvalidateRect(hwnd, None, False)
            user.PostMessageW(hwnd, 0, 0, 0)
            wake = now + .03
        time.sleep(.03 if png else .005)
    assert not request.exists(), 'No state dump'
    return json.loads(Path(str(base) + '.json').read_text(encoding='utf-8'))
