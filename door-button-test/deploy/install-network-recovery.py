"""Guarded server-only deployment for v3's read-only request lookup.

Run from a private staging directory beside the new app.py as the service
account. Does not operate doors, change request records, or expose credentials.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import tempfile
import time
import urllib.request

ROOT = Path('/opt/unifi-access')
SOURCE = Path(__file__).resolve().parent / 'app.py'
EXPECTED = 'a3ab6e6ed4fc5fd645718fa9afeb6c85d5c4af00cfe2d506ce6c469d263a8194'
DOOR = 'a1614180-d15d-49e7-8179-accbb6685a5c'
REQUEST = 'c0ef1ca8-f3c5-4a25-a603-119d897c2859'

def get(path, token=None):
    headers = {'Authorization': 'Bearer ' + token} if token else {}
    req = urllib.request.Request('http://127.0.0.1:5001' + path, headers=headers)
    with urllib.request.urlopen(req, timeout=10) as response:
        return json.load(response)

def restart():
    subprocess.run(['sudo', '-n', '/usr/bin/systemctl', 'restart', 'door-lock-toggle.service'], check=True)

def main():
    if hashlib.sha256((ROOT / 'app.py').read_bytes()).hexdigest() != EXPECTED:
        raise RuntimeError('Production changed; review before installing')
    compile(SOURCE.read_text(), 'app.py', 'exec')
    state = [d for d in get('/api/list')['doors'] if d['id'] == DOOR]
    if len(state) != 1 or state[0]['lockRule'] != 'lock':
        raise RuntimeError('Door must be reported locked for this maintenance')
    with sqlite3.connect('file:/var/lib/unifi-access/door_state.db?mode=ro', uri=True) as db:
        if db.execute('SELECT COUNT(*) FROM timed_unlocks').fetchone()[0]:
            raise RuntimeError('Timers present; maintenance needs review')
    backup = Path(tempfile.mkdtemp(prefix='network-recovery-backup-', dir=ROOT))
    shutil.copy2(ROOT / 'app.py', backup / 'app.py')
    print('Backup:', backup, flush=True)
    temporary = ROOT / 'app.py.network-recovery-new'
    if temporary.exists():
        raise RuntimeError('Unexpected staging file exists')
    shutil.copy2(SOURCE, temporary)
    os.replace(temporary, ROOT / 'app.py')
    try:
        restart()
        token = (ROOT / '.button-door-access-hub-01.token').read_text().strip()
        for attempt in range(10):
            try:
                result = get('/api/button/v1/state?door_id=' + DOOR + '&request_id=' + REQUEST, token)
                if result.get('request_status') == 'operator_resolved' and result.get('request_id') == REQUEST:
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError('Read-only recovery endpoint verification failed')
    except Exception:
        shutil.copy2(backup / 'app.py', ROOT / 'app.py')
        restart()
        raise
    print('Recovery endpoint verified with scoped token; no door command or request-record change.')

if __name__ == '__main__':
    main()
