"""Exercise the Eego service using a single-use URL and a range source without ETag."""
import argparse
import http.server
import json
from pathlib import Path
import subprocess
import tempfile
import threading
import time

data = bytes(range(256)) * 8192
seen = []


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        interval = self.headers.get('Range')
        seen.append((self.path, interval))
        if self.path == '/blocked' or (self.path == '/single' and (interval or seen.count(('/single', None)) > 1)):
            self.send_error(403)
            return
        self.send_response(206 if interval else 200)
        payload = data
        if interval:
            assert interval == 'bytes=0-0'
            payload = data[:1]
            self.send_header('Content-Range', f'bytes 0-0/{len(data)}')
        self.send_header('Content-Length', str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def log_message(self, *args):
        pass


parser = argparse.ArgumentParser()
parser.add_argument('host', type=Path)
args = parser.parse_args()
with tempfile.TemporaryDirectory() as tmp, http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with subprocess.Popen([args.host.resolve(), '--data-dir', tmp], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True, encoding='utf8') as host:
        def request(op, **fields):
            host.stdin.write(json.dumps(dict(op=op, requestId=op, **fields)) + '\n')
            host.stdin.flush()
            result = json.loads(host.stdout.readline())
            assert result['ok'], result
            return result

        try:
            for name in ('single', 'untagged'):
                url = f'http://127.0.0.1:{server.server_port}/{name}'
                ident = request('create', url=url, destination=tmp, browserDownload=name=='single')['id']
                for attempt in range(150):
                    task = next(t for t in request('list')['tasks'] if t['id'] == ident)
                    if task['status'] in ('completed', 'failed'):
                        break
                    time.sleep(0.1)
                assert task['status'] == 'completed', task
                assert Path(task['path']).read_bytes() == data
            assert seen == [('/single', None), ('/untagged', 'bytes=0-0'), ('/untagged', None)], seen
            print('Both native downloads completed with identical bytes and expected request counts.')
            url = f'http://127.0.0.1:{server.server_port}/blocked'
            ident = request('create', url=url, destination=tmp, browserDownload=True)['id']
            def status():
                return next(t for t in request('list')['tasks'] if t['id'] == ident)
            for _ in range(150):
                if status()['status'] == 'failed':
                    break
                time.sleep(.1)
            assert status()['error']['code'] == 'BROWSER_AUTHORIZATION_REQUIRED'
            request('browserUpdate', id=ident, url=url, state='in_progress', path='', received=10, total=len(data))
            assert status()['status'] == 'downloading' and status()['bytes'] == 10
            saved = Path(tmp) / 'browser.pdf'
            saved.write_bytes(data)
            request('browserUpdate', id=ident, url=url, state='complete', path=str(saved),
                    received=len(data), total=len(data))
            assert status()['status'] == 'completed' and Path(status()['path']) == saved
            request('batch', action='remove', ids=[ident], deleteFiles=True)
            assert all(t['id'] != ident for t in request('list')['tasks'])
            assert saved.read_bytes() == data
            print('403 recovery, progress, file path and browser file preservation passed.')
        finally:
            request('shutdown')
            server.shutdown()
