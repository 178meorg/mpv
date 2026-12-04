"""Usage: python test/bluray_webdav_iso.py MPV BLURAY_ISO (title > 2s)."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import re
import subprocess
import sys
import threading


image = Path(sys.argv[2])
size = image.stat().st_size
ranges = []
# Path separators and already escaped query data must reach the server verbatim.
request_target = '/library/sub%20dir/disc.ISO?ticket=part%5Ctwo%2Fend'


class DiscServer(BaseHTTPRequestHandler):
    def do_GET(self):
        match = re.fullmatch(r'bytes=(\d+)-(\d+)', self.headers.get('Range', ''))
        if (not match or self.path != request_target
                or self.headers.get('Cookie') != 'session=test'):
            self.send_error(403)
            return
        start, end = map(int, match.groups())
        end = min(end, size - 1)
        if start > end:
            self.send_error(416)
            return
        self.send_response(206)
        self.send_header('Content-Range', f'bytes {start}-{end}/{size}')
        self.send_header('Content-Length', str(end - start + 1))
        self.end_headers()
        ranges.append((start, end))
        with image.open('rb') as source:
            source.seek(start)
            self.wfile.write(source.read(end - start + 1))

    def log_message(self, fmt, *args):
        pass


with ThreadingHTTPServer(('127.0.0.1', 0), DiscServer) as server:
    thread = threading.Thread(target=server.serve_forever)
    thread.start()
    try:
        subprocess.run([sys.argv[1], '--no-config', '--vo=null', '--ao=null',
                        '--frames=3', '--start=2', '--bluray-min-title-length=0',
                        '--http-header-fields=Cookie: session=test',
                        f'--bluray-device=http://127.0.0.1:{server.server_port}{request_target}',
                        'bd-webdav-iso://longest/'], check=True, timeout=30)
    finally:
        server.shutdown()
        thread.join()
assert any(start > 0 for start, end in ranges), ranges
