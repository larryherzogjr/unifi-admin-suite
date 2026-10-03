"""Guarded server-only deployment; preserves timers and never sends a toggle.

Run as the service account beside staged app.py, state_store.py and
ensure_all_locked.py. Keep buttons/web controls idle during installation.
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
from datetime import datetime, timezone, timedelta

ROOT = Path('/opt/unifi-access')
STAGE = Path(__file__).resolve().parent
DB = '/var/lib/unifi-access/door_state.db'
EXPECTED = {
    'app.py': '05749ea738e806c6011967f38eb2b8fd32cfdcb192c63c359bdac705c23a4454',
    'state_store.py': '9174c47712593c199bc7c964b714332b24b9fb3fb5da2423c4d0b7b681782700',
    'ensure_all_locked.py': '09cf6a73a3e95bd1dab355ec53a95f8eb0336f1d73f509f40ece1a9e7d341f0c',
}

def restart():
    subprocess.run(['sudo', '-n', '/usr/bin/systemctl', 'restart', 'door-lock-toggle.service'], check=True)

def timers(db):
    return [dict(r) for r in db.execute('SELECT * FROM timed_unlocks ORDER BY door_id')]

def main():
    for name, digest in EXPECTED.items():
        if hashlib.sha256((ROOT / name).read_bytes()).hexdigest() != digest:
            raise RuntimeError('Production changed: ' + name)
        compile((STAGE / name).read_text(), name, 'exec')
    running = subprocess.run(['systemctl', 'is-active', 'door-ensure-all-locked.service'], capture_output=True, text=True)
    if running.stdout.strip() != 'inactive':
        raise RuntimeError('Nightly safety service must be inactive during deployment')
    db = sqlite3.connect('file:' + DB + '?mode=rw', uri=True, timeout=5)
    db.row_factory = sqlite3.Row
    before = timers(db)
    if db.execute("SELECT COUNT(*) FROM button_requests WHERE action_taken='pending'").fetchone()[0]:
        raise RuntimeError('Review existing pending requests before enabling automatic recovery')
    for row in before:
        if datetime.fromisoformat(row['lock_at']) < datetime.now(timezone.utc) + timedelta(minutes=5):
            raise RuntimeError('Deadline too close for maintenance; wait or review')
    backup = Path(tempfile.mkdtemp(prefix='intent-recovery-backup-', dir=ROOT))
    for name in EXPECTED:
        shutil.copy2(ROOT / name, backup / name)
    with sqlite3.connect(str(backup / 'door_state.db')) as saved:
        db.backup(saved)
    os.chmod(backup / 'door_state.db', 0o600)
    print('Backup:', backup, flush=True)
    try:
        for name in EXPECTED:
            temporary = ROOT / (name + '.intent-recovery-new')
            if temporary.exists():
                raise RuntimeError('Unexpected staging file: ' + str(temporary))
            shutil.copy2(STAGE / name, temporary)
            os.replace(temporary, ROOT / name)
        restart()
        for attempt in range(10):
            try:
                with urllib.request.urlopen('http://127.0.0.1:5001/api/list', timeout=10) as response:
                    health = json.load(response)
                if health.get('ok'):
                    break
            except OSError:
                pass
            time.sleep(1)
        else:
            raise RuntimeError('Service health check failed')
        if timers(db) != before:
            raise RuntimeError('Timer changed during maintenance; review concurrent action')
        db.execute('SELECT COUNT(*) FROM door_intents').fetchone()
    except Exception:
        for name in EXPECTED:
            shutil.copy2(backup / name, ROOT / name)
        restart()
        # Never roll a live deadline database backward. New table is additive.
        raise
    print('Healthy; all existing timer fields unchanged. No test door commands sent.')
    print('Deadlines:', json.dumps([{k:r[k] for k in ('door_id','lock_at','duration_min')} for r in before]))
    db.close()

if __name__ == '__main__':
    main()
