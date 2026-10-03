import importlib.util
import sys
import tempfile
import threading
import types
import unittest
import uuid
from collections import defaultdict
from datetime import timedelta
from pathlib import Path
from unittest.mock import Mock, patch


SERVICE_DIR = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SERVICE_DIR))

from state_store import DoorStateStore, utc_now


MODULE_TEMP = tempfile.TemporaryDirectory()
fake_config = types.ModuleType("config")
fake_config.ACCESS_HOST = "access.test"
fake_config.ACCESS_PORT = 12445
fake_config.API_TOKEN = "upstream-token"
fake_config.VERIFY_SSL = False
fake_config.FLASK_HOST = "127.0.0.1"
fake_config.FLASK_PORT = 5001
fake_config.FLASK_DEBUG = False
fake_config.INCLUDED_DOORS = []
fake_config.MAX_RETRIES = 1
fake_config.RETRY_DELAY = 0
fake_config.REQUEST_TIMEOUT = 1
fake_config.UNIFI_NETWORK = None
fake_config.STATE_DB_PATH = str(Path(MODULE_TEMP.name) / "import.db")
fake_config.BUTTON_UNLOCK_MINUTES = 180
fake_config.BUTTON_REQUEST_TTL_HOURS = 24
fake_config.DOOR_CACHE_INTERVAL = 5
fake_config.DOOR_CACHE_MAX_AGE = 30
fake_config.DEADLINE_SWEEP_INTERVAL = 15
fake_config.DOOR_CONFIRM_ATTEMPTS = 1
fake_config.DOOR_CONFIRM_DELAY = 0
fake_config.BUTTON_CONFIRM_SECONDS = 0
fake_config.BUTTON_DEVICES = {
    "button-test-01": {"token": "test-token", "door_ids": ["door-1"]}
}
sys.modules["config"] = fake_config


def load_module(name, filename):
    spec = importlib.util.spec_from_file_location(name, SERVICE_DIR / filename)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


door_app = load_module("door_button_app", "app.py")
safety = load_module("door_safety_app", "ensure_all_locked.py")


class FakeAccess:
    def __init__(self):
        self.doors = {
            "door-1": {
                "id": "door-1",
                "name": "Main Entrance",
                "type": "door",
                "door_lock_relay_status": "lock",
                "door_position_status": "closed",
            }
        }
        self.list_calls = 0
        self.lock_calls = 0
        self.unlock_calls = 0
        self.fail_list = False
        self.fail_lock = False
        self.fail_unlock = False
        self.raise_after_unlock = False

    def list_doors(self):
        self.list_calls += 1
        if self.fail_list:
            raise RuntimeError("controller unavailable")
        return [dict(door) for door in self.doors.values()]

    @staticmethod
    def door_summary(door):
        lock_status = door.get("door_lock_relay_status", "unknown")
        return {
            "id": door["id"],
            "name": door["name"],
            "type": door.get("type", ""),
            "lockRule": lock_status,
            "isUnlocked": lock_status == "unlock",
            "doorStatus": door.get("door_position_status", ""),
        }

    def lock_door(self, door_id):
        self.lock_calls += 1
        if self.fail_lock:
            raise RuntimeError("lock failed")
        self.doors[door_id]["door_lock_relay_status"] = "lock"

    def unlock_door(self, door_id):
        self.unlock_calls += 1
        if self.fail_unlock:
            raise RuntimeError("unlock failed")
        self.doors[door_id]["door_lock_relay_status"] = "unlock"
        if self.raise_after_unlock:
            raise RuntimeError("response lost after unlock")


class StateStoreTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.path = str(Path(self.temp.name) / "state.db")
        self.store = DoorStateStore(self.path)

    def tearDown(self):
        self.temp.cleanup()

    def test_deadline_survives_new_store_instance(self):
        now = utc_now()
        self.store.save_timed_unlock(
            "door-1", "Main Entrance", now, now + timedelta(hours=3), 180, "web"
        )
        reopened = DoorStateStore(self.path)
        row = reopened.get_timed_unlock("door-1")
        self.assertEqual(row["duration_min"], 180)
        self.assertTrue(reopened.is_valid_active_unlock(row, now))

    def test_invalid_or_expired_deadline_is_not_active(self):
        now = utc_now()
        row = self.store.save_timed_unlock(
            "door-1", "Main Entrance", now - timedelta(hours=4), now - timedelta(hours=1), 180, "web"
        )
        self.assertFalse(self.store.is_valid_active_unlock(row, now))
        self.assertEqual(len(self.store.list_expired_timed_unlocks(now)), 1)

    def test_pending_request_completes_and_replays(self):
        request_id = str(uuid.uuid4())
        self.assertTrue(self.store.begin_button_request(request_id, "button-1", "door-1"))
        self.assertFalse(self.store.begin_button_request(request_id, "button-1", "door-1"))
        self.assertEqual(self.store.get_button_request(request_id)["action_taken"], "pending")
        result = {"door_id": "door-1", "locked": False}
        self.store.complete_button_request(request_id, "unlocked_180", result)
        self.assertEqual(self.store.get_button_request(request_id)["result"], result)

    def test_pruning_retains_unresolved_requests(self):
        old = utc_now() - timedelta(days=2)
        self.store.begin_button_request("pending", "button", "door", old)
        self.store.save_button_request("complete", "button", "door", "locked", {}, old)
        self.assertEqual(self.store.prune_button_requests(), 1)
        self.assertIsNotNone(self.store.get_button_request("pending"))


class ButtonApiTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        door_app.state_store = DoorStateStore(str(Path(self.temp.name) / "state.db"))
        door_app.access_api = FakeAccess()
        door_app.audit_helper.write = Mock()
        door_app._door_locks = defaultdict(threading.Lock)
        with door_app._door_cache_lock:
            door_app._door_cache = {}
            door_app._door_cache_refreshed_at = None
            door_app._door_cache_error = None
        door_app._fetch_live_doors()
        door_app.app.config.update(TESTING=True)
        self.client = door_app.app.test_client()
        self.headers = {"Authorization": "Bearer test-token"}

    def tearDown(self):
        self.temp.cleanup()

    def post_toggle(self, request_id=None, **extra):
        body = {
            "door_id": "door-1",
            "request_id": request_id or str(uuid.uuid4()),
            "duration_min": 180,
        }
        body.update(extra)
        return self.client.post(
            "/api/button/v1/toggle", json=body, headers=self.headers
        )

    def test_state_requires_auth_and_uses_cache(self):
        response = self.client.get("/api/button/v1/state?door_id=door-1")
        self.assertEqual(response.status_code, 401)
        self.assertEqual(door_app.access_api.list_calls, 1)

        response = self.client.get(
            "/api/button/v1/state?door_id=door-1",
            headers={"Authorization": "Bearer n\N{LATIN SMALL LETTER O WITH DIAERESIS}pe"},
        )
        self.assertEqual(response.status_code, 401)

        response = self.client.get(
            "/api/button/v1/state?door_id=door-1", headers=self.headers
        )
        self.assertEqual(response.status_code, 200)
        self.assertTrue(response.get_json()["locked"])
        self.assertEqual(door_app.access_api.list_calls, 1)

    def test_state_rejects_stale_cache(self):
        with door_app._door_cache_lock:
            door_app._door_cache_refreshed_at = utc_now() - timedelta(seconds=31)
        response = self.client.get(
            "/api/button/v1/state?door_id=door-1", headers=self.headers
        )
        self.assertEqual(response.status_code, 503)

    def test_locked_press_unlocks_for_fixed_duration_and_replay_is_safe(self):
        request_id = str(uuid.uuid4())
        first = self.post_toggle(request_id)
        self.assertEqual(first.status_code, 200)
        self.assertFalse(first.get_json()["locked"])
        self.assertFalse(first.get_json()["replayed"])
        self.assertEqual(door_app.access_api.unlock_calls, 1)
        row = door_app.state_store.get_timed_unlock("door-1")
        self.assertEqual(row["duration_min"], 180)
        self.assertEqual(row["source"], "button:button-test-01")

        replay = self.post_toggle(request_id)
        self.assertEqual(replay.status_code, 200)
        self.assertTrue(replay.get_json()["replayed"])
        self.assertEqual(door_app.access_api.unlock_calls, 1)

    def test_uuid_is_canonicalized_before_idempotency_lookup(self):
        request_id = str(uuid.uuid4())
        first = self.post_toggle(request_id.upper())
        self.assertEqual(first.status_code, 200)
        self.assertEqual(first.get_json()["request_id"], request_id)

        replay = self.post_toggle(request_id)
        self.assertEqual(replay.status_code, 200)
        self.assertTrue(replay.get_json()["replayed"])
        self.assertEqual(door_app.access_api.unlock_calls, 1)

    def test_non_object_json_is_rejected_without_door_action(self):
        response = self.client.post(
            "/api/button/v1/toggle", json=["not", "an", "object"], headers=self.headers
        )
        self.assertEqual(response.status_code, 400)
        self.assertEqual(door_app.access_api.lock_calls, 0)
        self.assertEqual(door_app.access_api.unlock_calls, 0)

    def test_green_press_locks_and_clears_deadline(self):
        self.assertEqual(self.post_toggle().status_code, 200)
        second = self.post_toggle()
        self.assertEqual(second.status_code, 200)
        self.assertTrue(second.get_json()["locked"])
        self.assertEqual(door_app.access_api.lock_calls, 1)
        self.assertIsNone(door_app.state_store.get_timed_unlock("door-1"))

    def test_duration_is_fixed_and_door_is_token_scoped(self):
        response = self.post_toggle(duration_min=60)
        self.assertEqual(response.status_code, 400)
        response = self.client.post(
            "/api/button/v1/toggle",
            json={"door_id": "door-2", "request_id": str(uuid.uuid4()), "duration_min": 180},
            headers=self.headers,
        )
        self.assertEqual(response.status_code, 403)
        self.assertEqual(door_app.access_api.unlock_calls, 0)

    def test_concurrent_operation_returns_conflict(self):
        lock = door_app._get_door_lock("door-1")
        lock.acquire()
        try:
            response = self.post_toggle()
        finally:
            lock.release()
        self.assertEqual(response.status_code, 409)
        self.assertEqual(door_app.access_api.unlock_calls, 0)

    def test_lost_command_response_is_confirmed_as_success(self):
        door_app.access_api.raise_after_unlock = True
        response = self.post_toggle()
        self.assertEqual(response.status_code, 200)
        self.assertFalse(response.get_json()["locked"])
        self.assertIsNotNone(door_app.state_store.get_timed_unlock("door-1"))

    def test_delayed_confirmation_only_repeats_reads(self):
        clock = [0.0]
        def sleep(seconds):
            clock[0] += seconds
        def live(_):
            return {"lockRule": "lock" if clock[0] >= 4 else "unlock"}
        with patch.object(door_app.time, "monotonic", side_effect=lambda: clock[0]), \
             patch.object(door_app.time, "sleep", side_effect=sleep), \
             patch.object(door_app, "_find_live_door", side_effect=live):
            result = door_app._command_and_confirm("door-1", True, settle_seconds=10)
        self.assertEqual(result["lockRule"], "lock")
        self.assertEqual(door_app.access_api.lock_calls, 1)
        self.assertGreaterEqual(clock[0], 4)

    def pending(self, locked, old=False):
        request_id = str(uuid.uuid4())
        door_app.state_store.begin_button_request(request_id, "button-test-01", "door-1",
            utc_now() - timedelta(minutes=2) if old else None)
        door_app.state_store.set_button_intent(request_id, {
            "target_locked": locked, "prior_timer": door_app.state_store.get_timed_unlock("door-1")})
        return request_id

    def test_pending_lock_reconciles_without_another_command(self):
        self.post_toggle()
        request_id = self.pending(True)
        door_app.access_api.doors["door-1"]["door_lock_relay_status"] = "lock"
        response = self.post_toggle(request_id)
        self.assertEqual(response.status_code, 200)
        self.assertTrue(response.get_json()["replayed"])
        self.assertEqual(door_app.access_api.lock_calls, 0)
        self.assertIsNone(door_app.state_store.get_timed_unlock("door-1"))

    def test_pending_retry_during_original_operation_is_retryable(self):
        request_id = self.pending(True)
        lock = door_app._get_door_lock("door-1")
        lock.acquire()
        try:
            response = self.post_toggle(request_id)
        finally:
            lock.release()
        self.assertEqual(response.status_code, 409)
        self.assertEqual(response.get_json()["error"], "request is still being reconciled")

    def recovery(self, request_id, headers=None):
        return self.client.get('/api/button/v1/state',
            query_string={'door_id': 'door-1', 'request_id': request_id},
            headers=self.headers if headers is None else headers)

    def test_network_recovery_reads_original_outcome_not_current_state(self):
        request_id = str(uuid.uuid4())
        self.post_toggle(request_id)
        self.post_toggle() # Door is now locked but original request unlocked it.
        calls = (door_app.access_api.lock_calls, door_app.access_api.unlock_calls, door_app.access_api.list_calls)
        door_app._door_cache_refreshed_at = None
        response = self.recovery(request_id)
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.get_json()['request_status'], 'completed')
        self.assertFalse(response.get_json()['locked'])
        self.assertEqual(calls, (door_app.access_api.lock_calls, door_app.access_api.unlock_calls, door_app.access_api.list_calls))

    def test_network_recovery_unknown_and_pending_never_execute(self):
        request_id = self.pending(True)
        self.assertEqual(self.recovery(request_id).get_json()['request_status'], 'pending')
        self.assertEqual(self.recovery(str(uuid.uuid4())).get_json()['request_status'], 'unknown')
        self.assertEqual(door_app.access_api.lock_calls, 0)
        self.assertEqual(door_app.access_api.unlock_calls, 0)
        self.assertEqual(door_app.state_store.get_button_request(request_id)['action_taken'], 'pending')

    def test_network_recovery_requires_auth_scope_and_valid_id(self):
        request_id = str(uuid.uuid4())
        door_app.state_store.begin_button_request(request_id, 'foreign-device', 'door-1')
        self.assertEqual(self.recovery(request_id).status_code, 404)
        self.assertEqual(self.recovery(request_id, {}).status_code, 401)
        self.assertEqual(self.recovery('bad').status_code, 400)

    def test_network_recovery_returns_explicit_operator_resolution(self):
        request_id = self.pending(True)
        door_app.state_store.complete_button_request(request_id, 'operator_reconciled_locked',
            {'locked': True, 'lock_at': None})
        result = self.recovery(request_id).get_json()
        self.assertEqual(result['request_status'], 'operator_resolved')
        self.assertEqual(result['request_id'], request_id)
        self.assertTrue(result['locked'])

    def test_failed_confirmation_then_late_state_reconciles_once(self):
        self.post_toggle()
        door_app.access_api.fail_lock = True
        request_id = str(uuid.uuid4())
        self.assertEqual(self.post_toggle(request_id).status_code, 503)
        self.assertTrue(door_app.state_store.get_button_request(request_id)["result"]["target_locked"])
        door_app.access_api.doors["door-1"]["door_lock_relay_status"] = "lock"
        self.assertEqual(self.post_toggle(request_id).status_code, 200)
        self.assertEqual(door_app.access_api.lock_calls, 1)
        self.assertIsNone(door_app.state_store.get_timed_unlock("door-1"))

    def test_foreign_pending_request_cannot_be_reconciled(self):
        request_id = str(uuid.uuid4())
        door_app.state_store.begin_button_request(request_id, "other-device", "door-1")
        door_app.state_store.set_button_intent(request_id, {"target_locked": True, "prior_timer": None})
        self.assertEqual(self.post_toggle(request_id).status_code, 409)
        self.assertEqual(door_app.state_store.get_button_request(request_id)["action_taken"], "pending")

    def test_pending_unlock_preserves_original_deadline(self):
        request_id = self.pending(False)
        now = utc_now()
        timer = door_app.state_store.save_timed_unlock("door-1", "Main", now,
            now + timedelta(hours=3), 180, "button:button-test-01", request_id)
        door_app.access_api.doors["door-1"]["door_lock_relay_status"] = "unlock"
        response = self.post_toggle(request_id)
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.get_json()["lock_at"], timer["lock_at"])
        self.assertEqual(door_app.access_api.unlock_calls, 0)

    def test_old_or_legacy_pending_is_not_reinterpreted(self):
        request_id = self.pending(True, old=True)
        self.assertEqual(self.post_toggle(request_id).status_code, 409)
        legacy = str(uuid.uuid4())
        door_app.state_store.begin_button_request(legacy, "button-test-01", "door-1")
        self.assertEqual(self.post_toggle(legacy).status_code, 409)
        self.assertEqual(door_app.access_api.lock_calls, 0)

    def test_reconciliation_does_not_clear_replacement_timer(self):
        request_id = self.pending(True)
        now = utc_now()
        timer = door_app.state_store.save_timed_unlock("door-1", "Main", now,
            now + timedelta(hours=1), 60, "web")
        self.assertEqual(self.post_toggle(request_id).status_code, 409)
        self.assertEqual(door_app.state_store.get_timed_unlock("door-1"), timer)

    def test_pending_unlock_without_own_timer_stays_pending(self):
        request_id = self.pending(False)
        door_app.access_api.doors["door-1"]["door_lock_relay_status"] = "unlock"
        self.assertEqual(self.post_toggle(request_id).status_code, 409)
        self.assertEqual(door_app.access_api.unlock_calls, 0)

    def test_failed_button_unlock_keeps_deadline_for_delayed_effect(self):
        door_app.access_api.fail_unlock = True
        response = self.post_toggle()
        self.assertEqual(response.status_code, 503)
        self.assertIsNotNone(door_app.state_store.get_timed_unlock("door-1"))

    def test_audit_failure_does_not_leave_success_pending(self):
        door_app.audit_helper.write.side_effect = RuntimeError("audit unavailable")
        request_id = str(uuid.uuid4())
        self.assertEqual(self.post_toggle(request_id).status_code, 503)
        replay = self.post_toggle(request_id)
        self.assertEqual(replay.status_code, 200)
        self.assertEqual(door_app.access_api.unlock_calls, 1)

    def fail_button_unlock(self):
        door_app.access_api.fail_unlock = True
        request_id = str(uuid.uuid4())
        self.assertEqual(self.post_toggle(request_id).status_code, 503)
        door_app.access_api.fail_unlock = False
        return request_id

    def test_background_unlock_retry_preserves_exact_deadline(self):
        request_id = self.fail_button_unlock()
        original = door_app.state_store.get_timed_unlock('door-1')
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.state_store.get_timed_unlock('door-1'), original)
        self.assertEqual(door_app.access_api.unlock_calls, 2)
        self.assertEqual(self.recovery(request_id).get_json()['request_status'], 'completed')
        self.assertEqual(door_app._recover_pending_requests(), 0)
        self.assertEqual(door_app.access_api.unlock_calls, 2)

    def test_background_lock_retry_clears_timer_only_when_confirmed(self):
        self.post_toggle()
        timer = door_app.state_store.get_timed_unlock('door-1')
        door_app.access_api.fail_lock = True
        request_id = str(uuid.uuid4())
        self.assertEqual(self.post_toggle(request_id).status_code, 503)
        self.assertEqual(door_app._recover_pending_requests(), 0)
        self.assertEqual(door_app.state_store.get_timed_unlock('door-1'), timer)
        door_app.access_api.fail_lock = False
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertIsNone(door_app.state_store.get_timed_unlock('door-1'))
        self.assertTrue(self.recovery(request_id).get_json()['locked'])

    def test_recovery_survives_store_restart(self):
        request_id = self.fail_button_unlock()
        timer = door_app.state_store.get_timed_unlock('door-1')
        door_app.state_store = DoorStateStore(door_app.state_store.path)
        door_app._door_locks = defaultdict(threading.Lock)
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.state_store.get_timed_unlock('door-1'), timer)
        self.assertEqual(self.recovery(request_id).get_json()['request_status'], 'completed')

    def test_newer_web_lock_supersedes_failed_unlock(self):
        request_id = self.fail_button_unlock()
        response = self.client.post('/api/toggle', json={'door_id':'door-1', 'lock':True})
        self.assertEqual(response.status_code, 200)
        calls = door_app.access_api.unlock_calls
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.access_api.unlock_calls, calls)
        self.assertEqual(self.recovery(request_id).get_json()['resolution'], 'superseded')

    def test_newer_web_intent_blocks_old_unlock_even_if_status_read_failed(self):
        request_id = self.fail_button_unlock()
        door_app.access_api.fail_list = True
        response = self.client.post('/api/toggle', json={'door_id':'door-1', 'lock':True})
        self.assertEqual(response.status_code, 500)
        door_app.access_api.fail_list = False
        calls = door_app.access_api.unlock_calls
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.access_api.unlock_calls, calls)
        self.assertEqual(self.recovery(request_id).get_json()['resolution'], 'superseded')

    def test_newer_timed_unlock_survives_old_failed_lock(self):
        self.post_toggle()
        door_app.access_api.fail_lock = True
        request_id = str(uuid.uuid4())
        self.assertEqual(self.post_toggle(request_id).status_code, 503)
        door_app.access_api.fail_lock = False
        self.assertEqual(self.client.post('/api/timed-unlock', json={'door_id':'door-1', 'minutes':60}).status_code, 200)
        timer = door_app.state_store.get_timed_unlock('door-1')
        calls = door_app.access_api.lock_calls
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.access_api.lock_calls, calls)
        self.assertEqual(door_app.state_store.get_timed_unlock('door-1'), timer)
        self.assertEqual(self.recovery(request_id).get_json()['lock_at'], timer['lock_at'])

    def test_deadline_expiry_never_retries_unlock(self):
        request_id = self.fail_button_unlock()
        future = utc_now() + timedelta(hours=4)
        calls = door_app.access_api.unlock_calls
        self.assertEqual(door_app._sweep_expired_unlocks(future), 1)
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.access_api.unlock_calls, calls)
        self.assertTrue(self.recovery(request_id).get_json()['locked'])

    def test_fault_before_dispatch_does_not_create_new_action(self):
        door_app.access_api.fail_list = True
        request_id = str(uuid.uuid4())
        self.assertEqual(self.post_toggle(request_id).status_code, 503)
        self.assertEqual(door_app._recover_pending_requests(), 0)
        door_app.access_api.fail_list = False
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.access_api.unlock_calls, 0)
        self.assertEqual(self.recovery(request_id).get_json()['resolution'], 'not_dispatched')

    def test_predispatch_fault_preserves_existing_unlock(self):
        self.post_toggle()
        timer = door_app.state_store.get_timed_unlock('door-1')
        door_app.access_api.fail_list = True
        request_id = str(uuid.uuid4())
        self.assertEqual(self.post_toggle(request_id).status_code, 503)
        self.assertEqual(door_app._recover_pending_requests(), 0)
        self.assertEqual(door_app.state_store.get_timed_unlock('door-1'), timer)
        door_app.access_api.fail_list = False
        self.assertEqual(door_app._recover_pending_requests(), 1)
        self.assertEqual(door_app.access_api.unlock_calls, 1)
        self.assertEqual(door_app.access_api.lock_calls, 0)
        self.assertEqual(door_app.state_store.get_timed_unlock('door-1'), timer)

    def test_expired_intent_cannot_unlock_even_before_sweeper(self):
        self.fail_button_unlock()
        calls = door_app.access_api.unlock_calls
        future = utc_now() + timedelta(hours=4)
        with patch('state_store.utc_now', return_value=future), patch.object(door_app, 'utc_now', return_value=future):
            self.assertEqual(door_app._recover_pending_requests(), 0)
            self.assertEqual(door_app.access_api.unlock_calls, calls)
            self.assertEqual(door_app._sweep_expired_unlocks(future), 1)
            self.assertEqual(door_app._recover_pending_requests(), 1)

    def test_offline_controller_cannot_cancel_pending_unlock_deadline(self):
        self.fail_button_unlock()
        timer = door_app.state_store.get_timed_unlock('door-1')
        door_app.access_api.fail_list = True
        self.assertEqual(door_app._recover_pending_requests(), 0)
        self.assertEqual(door_app.state_store.get_timed_unlock('door-1'), timer)

    def test_other_process_lock_blocks_background_recovery(self):
        self.fail_button_unlock()
        independent = DoorStateStore(door_app.state_store.path).operation_lock('door-1')
        with independent:
            self.assertEqual(door_app._recover_pending_requests(), 0)
        self.assertEqual(door_app._recover_pending_requests(), 1)

    def test_recovery_keeps_legacy_unknown_pending(self):
        request_id = str(uuid.uuid4())
        door_app.state_store.begin_button_request(request_id, 'button-test-01', 'door-1')
        self.assertEqual(door_app._recover_pending_requests(), 0)
        self.assertEqual(self.recovery(request_id).get_json()['request_status'], 'pending')

    def test_expired_deadline_retries_until_lock_is_confirmed(self):
        now = utc_now()
        door_app.access_api.doors["door-1"]["door_lock_relay_status"] = "unlock"
        door_app.state_store.save_timed_unlock(
            "door-1",
            "Main Entrance",
            now - timedelta(hours=3),
            now - timedelta(seconds=1),
            180,
            "button:button-test-01",
        )
        door_app.access_api.fail_lock = True
        self.assertEqual(door_app._sweep_expired_unlocks(now), 0)
        self.assertIsNotNone(door_app.state_store.get_timed_unlock("door-1"))

        door_app.access_api.fail_lock = False
        self.assertEqual(door_app._sweep_expired_unlocks(now), 1)
        self.assertIsNone(door_app.state_store.get_timed_unlock("door-1"))
        self.assertEqual(
            door_app.access_api.doors["door-1"]["door_lock_relay_status"], "lock"
        )


class SafetyReconciliationTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.store = DoorStateStore(str(Path(self.temp.name) / "state.db"))
        self.access = FakeAccess()
        safety.access_api = self.access

    def tearDown(self):
        self.temp.cleanup()

    def test_valid_unlock_crossing_7pm_is_preserved(self):
        now = utc_now()
        self.access.doors["door-1"]["door_lock_relay_status"] = "unlock"
        self.store.save_timed_unlock(
            "door-1", "Main Entrance", now, now + timedelta(hours=3), 180, "web"
        )
        result = safety.run_safety_check(store=self.store, now=now)
        self.assertEqual(result["preserved"], 1)
        self.assertEqual(self.access.lock_calls, 0)

    def test_valid_timer_preserved_while_relay_still_reports_locked(self):
        now = utc_now()
        timer = self.store.save_timed_unlock('door-1', 'Main', now, now + timedelta(hours=3), 180, 'button:button-test-01')
        result = safety.run_safety_check(store=self.store, now=now)
        self.assertEqual(result['preserved'], 1)
        self.assertEqual(self.store.get_timed_unlock('door-1'), timer)
        self.assertEqual(self.access.lock_calls, 0)

    def test_overdue_unlock_is_locked_and_cleaned(self):
        now = utc_now()
        self.access.doors["door-1"]["door_lock_relay_status"] = "unlock"
        self.store.save_timed_unlock(
            "door-1",
            "Main Entrance",
            now - timedelta(hours=3),
            now - timedelta(seconds=1),
            180,
            "web",
        )
        result = safety.run_safety_check(store=self.store, now=now)
        self.assertEqual(result["fixed"], 1)
        self.assertIsNone(self.store.get_timed_unlock("door-1"))

    def test_failed_safety_lock_retains_deadline(self):
        now = utc_now()
        self.access.doors["door-1"]["door_lock_relay_status"] = "unlock"
        self.access.fail_lock = True
        self.store.save_timed_unlock(
            "door-1",
            "Main Entrance",
            now - timedelta(hours=3),
            now - timedelta(seconds=1),
            180,
            "web",
        )
        result = safety.run_safety_check(store=self.store, now=now)
        self.assertEqual(result["failed"], 1)
        self.assertIsNotNone(self.store.get_timed_unlock("door-1"))

    def test_dry_run_does_not_lock_or_delete(self):
        now = utc_now()
        self.access.doors["door-1"]["door_lock_relay_status"] = "unlock"
        self.store.save_timed_unlock(
            "door-1",
            "Main Entrance",
            now - timedelta(hours=3),
            now - timedelta(seconds=1),
            180,
            "web",
        )
        result = safety.run_safety_check(dry_run=True, store=self.store, now=now)
        self.assertEqual(result["candidates"], 1)
        self.assertEqual(self.access.lock_calls, 0)
        self.assertIsNotNone(self.store.get_timed_unlock("door-1"))


if __name__ == "__main__":
    unittest.main()
