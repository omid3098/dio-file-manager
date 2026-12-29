"""Serve GitHub-shaped metadata and the packed exe to the isolated PowerShell installer tests."""
import hashlib
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import subprocess
import sys
import threading


def main(powershell, exe):
    image = Path(exe).read_bytes()
    digest = 'sha256:' + hashlib.sha256(image).hexdigest()
    url = 'https://github.com/omid3098/dio-file-manager/releases/download/v1.2.3/dio-file-manager.exe'
    requests = []

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            requests.append(self.path)
            if self.path == '/asset':
                data, kind = image, 'application/octet-stream'
            else:
                asset = dict(name='dio-file-manager.exe', digest=digest, browser_download_url=url)
                assets = [dict(name='install.ps1', digest=digest), asset]
                if self.path == '/mismatch':
                    asset['digest'] = 'sha256:' + '0' * 64
                elif self.path == '/no-digest':
                    del asset['digest']
                elif self.path == '/bad-digest':
                    asset['digest'] += '0'
                elif self.path == '/bad-url':
                    asset['browser_download_url'] = url.replace('github.com', 'github.com.invalid')
                elif self.path == '/duplicate':
                    assets.append(asset)
                data, kind = json.dumps(dict(assets=assets)).encode(), 'application/json'
            self.send_response(200)
            self.send_header('Content-Type', kind)
            self.send_header('Content-Length', str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    with HTTPServer(('127.0.0.1', 0), Handler) as server:
        thread = threading.Thread(target=server.serve_forever)
        thread.start()
        try:
            subprocess.run([powershell, '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass',
                            '-File', Path(__file__).with_name('test_install.ps1'),
                            '-LoopbackPort', str(server.server_port), '-PackedExe', exe],
                           stdout=sys.stdout, stderr=sys.stderr, creationflags=subprocess.CREATE_NO_WINDOW,
                           check=True, timeout=60)
        finally:
            server.shutdown()
            thread.join()
    assert requests == ['/matching', '/asset', '/mismatch', '/asset', '/no-digest',
                        '/bad-digest', '/bad-url', '/duplicate'], requests


if __name__ == '__main__':
    main(*sys.argv[1:])
