"""One-time, host-specific server repair. Run with the service account's Python.

Stages app.py/state_store.py alongside this script. Never issues door commands.
Requires narrowly permitted sudo systemctl restart; preserves a rollback backup.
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
STAGE = Path(__file__).resolve().parent
EXPECTED = {
    'app.py': '1020e40f054f6bb8583cc51373191a5c3c0e14fbc947a17ecc0e1ace52caff46',
    'state_store.py': '0fcac69482267f04f648797c6e97e105ae774f508bb641b2a6d4a61024af6fbf',
}
DB = '/var/lib/unifi-access/door_state.db'
DOOR = 'a1614180-d15d-49e7-8179-accbb6685a5c'
REQUEST = 'c0ef1ca8-f3c5-4a25-a603-119d897c2859'

def locked_now():
    with urllib.request.urlopen('http://127.0.0.1:5001/api/list', timeout=15) as r:
        data = json.load(r)
    matches = [d for d in data['doors'] if d['id'] == DOOR]
    return len(matches) == 1 and matches[0]['lockRule'] == 'lock'

def restart():
    subprocess.run(['sudo', '-n', '/usr/bin/systemctl', 'restart', 'door-lock-toggle.service'], check=True)

def main():
    for name, digest in EXPECTED.items():
        if hashlib.sha256((ROOT / name).read_bytes()).hexdigest() != digest:
            raise RuntimeError('Production file changed; stop for review: ' + name)
        compile((STAGE / name).read_text(), name, 'exec')
    if not locked_now():
        raise RuntimeError('Door not reported locked; no changes made')
    db = sqlite3.connect('file:' + DB + '?mode=rw', uri=True, timeout=5)
    if db.execute('SELECT COUNT(*) FROM timed_unlocks').fetchone()[0]:
        raise RuntimeError('Existing timer requires review before restart')
    backup = Path(tempfile.mkdtemp(prefix='button-reconcile-backup-', dir=ROOT))
    for name in EXPECTED:
        shutil.copy2(ROOT / name, backup / name)
    with sqlite3.connect(str(backup / 'door_state.db')) as dest:
        db.backup(dest)
    os.chmod(backup / 'door_state.db', 0o600)
    print('Backup:', backup, flush=True)
    try:
        for name in EXPECTED:
            temporary = ROOT / (name + '.button-reconcile-new')
            if temporary.exists():
                raise RuntimeError('Unexpected staged target: ' + str(temporary))
            shutil.copy2(STAGE / name, temporary)
            os.replace(temporary, ROOT / name)
        restart()
        for attempt in range(10):
            try:
                if locked_now():
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError('Post-restart locked-state check failed')
    except Exception:
        for name in EXPECTED:
            shutil.copy2(backup / name, ROOT / name)
        restart()
        raise
    # Explicit operator resolution, not a claim the historical lock succeeded.
    # The later web lock superseded the failed confirmation. No action is replayed.
    db.execute('BEGIN IMMEDIATE')
    row = db.execute('SELECT device_id,door_id,action_taken,created_at FROM button_requests WHERE request_id=?', (REQUEST,)).fetchone()
    expected = ('button-door-access-hub-01', DOOR, 'pending', '2026-10-02T23:48:38+00:00')
    if row != expected or db.execute('SELECT COUNT(*) FROM timed_unlocks WHERE door_id=?', (DOOR,)).fetchone()[0]:
        db.rollback()
        raise RuntimeError('Server updated, but recovery preconditions changed; journal NOT resolved')
    result = {'door_id': DOOR, 'request_id': REQUEST, 'locked': True, 'lock_at': None,
              'recovery_reason': 'Operator reconciliation: later web lock confirmed, no active timer. Original command outcome uncertain; no command replayed.'}
    db.execute("UPDATE button_requests SET action_taken='operator_reconciled_locked',result_json=? WHERE request_id=? AND action_taken='pending'", (json.dumps(result), REQUEST))
    db.commit()
    db.close()
    print('Server update healthy. Specific legacy request administratively resolved; no door command sent.')
    print('Device still needs exact-ID offline USB recovery; no firmware upload required.')

if __name__ == '__main__':
    main()
