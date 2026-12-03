"""An unsuccessful disc probe still reads multiple files and directory entries."""
import collections
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import os
import subprocess
import sys
import threading


requests = collections.defaultdict(list)
paths = collections.defaultdict(set)


class DiscServer(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def missing(self):
        disc = self.path.split('/')[1]
        requests[disc].append(self.client_address)
        paths[disc].add((self.command, self.path))
        self.send_response(404)
        self.send_header('Content-Length', '0')
        self.end_headers()

    do_GET = do_PROPFIND = missing

    def log_message(self, fmt, *args):
        pass


with ThreadingHTTPServer(('127.0.0.1', 0), DiscServer) as server:
    thread = threading.Thread(target=server.serve_forever)
    thread.start()
    try:
        command = [sys.argv[1], '--no-config', '--ao=null', '--vo=null']
        for disc in ('first', 'second'):
            root = f'http://127.0.0.1:{server.server_port}/{disc}/'
            command += ['--{', f'--bluray-device={root}', 'bd-webdav://longest/', '--}']
        subprocess.run(command, env={**os.environ, 'no_proxy': '127.0.0.1'}, timeout=15)
    finally:
        server.shutdown()
        thread.join()

for disc in ('first', 'second'):
    assert ('GET', f'/{disc}/BDMV/index.bdmv') in paths[disc], paths
    assert len(requests[disc]) > 1, requests
    assert len(set(requests[disc])) == 1, requests
assert requests['first'][0] != requests['second'][0], requests
