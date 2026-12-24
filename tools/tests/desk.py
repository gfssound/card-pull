"""Start the Windows/Linux server (build/card-pull) with test cards and talk to its API.
   Used by the *_test.py scripts here. Run with python3 -I from the repo root."""
import json, os, subprocess, tempfile, time, urllib.parse, urllib.request

class Desk:
    def __init__(self, cards=(), home=None):
        self.home = home or tempfile.mkdtemp(prefix='cphome')
        os.makedirs(os.path.join(self.home, 'Desktop'), exist_ok=True)
        env = dict(os.environ, HOME=self.home, XDG_CONFIG_HOME=os.path.join(self.home, '.config'))
        self.p = subprocess.Popen(['./build/card-pull', '--no-window', *cards], env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.url = self.p.stdout.readline().strip()
        q = urllib.parse.urlparse(self.url)
        self.base = f'{q.scheme}://{q.netloc}'
        self.token = urllib.parse.parse_qs(q.query).get('t', [''])[0]
        for _ in range(50):
            try: self.get('status'); break
            except Exception: time.sleep(0.1)

    def _req(self, endpoint, data=None):
        body = urllib.parse.urlencode(data, doseq=True).encode() if data is not None else None
        r = urllib.request.Request(f'{self.base}/api/{endpoint}', data=body, headers={'X-Card-Pull-Token': self.token,
                                   'Content-Type': 'application/x-www-form-urlencoded'})
        try:
            with urllib.request.urlopen(r, timeout=600) as f: return json.loads(f.read() or b'{}')
        except urllib.error.HTTPError as e:
            j = json.loads(e.read() or b'{}'); j.setdefault('error', str(e)); j['status'] = e.code
            return j

    def get(self, endpoint): return self._req(endpoint)
    def post(self, endpoint, **data): return self._req(endpoint, data)

    def wait(self, timeout=900):
        t0 = time.time(); seen = False
        while time.time() - t0 < timeout:
            j = self.get('status').get('job', {})
            if j.get('running'): seen = True
            elif seen or time.time() - t0 > 2: return
            time.sleep(0.3)

    def takes(self): return self.get('takes')

    def close(self):
        try: self.post('quit')
        except Exception: pass
        try: self.p.wait(timeout=5)
        except Exception: self.p.kill()
