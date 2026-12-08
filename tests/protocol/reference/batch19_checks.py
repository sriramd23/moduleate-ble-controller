#!/usr/bin/env python3
"""Independent D45 boundary assertions; synthetic reference evidence only.

Expected values are written here from docs/dispatch-T03A-R2-batch19.md (D45),
never captured from model execution.  `--model PATH` loads a preserved model as
a negative control; its failures are expected and are not validation evidence.
"""
import copy
import importlib.util
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import author_device_flows as a  # noqa: E402
import evaluate_flows as ev  # noqa: E402
import state_model as m  # noqa: E402

if '--model' in sys.argv:
    i = sys.argv.index('--model')
    path = Path(sys.argv[i + 1]).resolve()
    del sys.argv[i:i + 2]
    spec = importlib.util.spec_from_file_location('boundary_model', path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    ev.state_model = m

ROOT = Path(__file__).resolve().parents[1]
DEADLINE, RESOURCE = 'rejected_TE_DEADLINE', 'rejected_TE_RESOURCE'


def selftest(**over):
    state = a.selftest_start('st', 1000, 5, 7)
    state.update(over)
    return state


def running(**over):
    state = a.base(run_state='RS_RUNNING', work_active=True, operation='run',
                   operation_token='run', now_ms=100, bound_session_id=a.S,
                   last_rx_seq=4, active_run_id=a.R, highest_run_id=a.R,
                   admit_seq=4, run_start_ms=100, last_owner_hb_ms=100,
                   selftest_overall=1, tx_seq=10, tx_generation=9,
                   counters={'accepted': 4})
    state.update(over)
    return state


def pending_tx():
    return a.tx('HEARTBEAT_ACK', 4, a.heartbeat_ack_payload(3, 0),
                'HEARTBEAT_ACK', 'RS_RUNNING', 9, 100, 100, 1000, 9)


def apply(state, event):
    return m.r2_apply_device(state, event)


def tick(now):
    return {'kind': 'tick', 'now_ms': now}


def lost(now):
    return {'kind': 'epoch_lost', 'now_ms': now}


def st_cancel(now, token='st', request_seq=None, **over):
    event = {'kind': 'cancel_done', 'now_ms': now, 'target': 'selftest',
             'request_seq': request_seq, 'operation_token': token,
             'session_id': a.S, 'boot_id': a.B}
    event.update(over)
    return event


def run_cancel(now, **over):
    event = {'kind': 'cancel_done', 'now_ms': now, 'target': 'run',
             'request_seq': None, 'operation_token': 'run', 'session_id': a.S,
             'boot_id': a.B, 'run_elapsed_us': 1000, 'missed_heartbeats': 0}
    event.update(over)
    return event


def tx_done(now, **over):
    event = {'kind': 'tx_done', 'now_ms': now, 'seq': 9, 'token': 9,
             'session_id': a.S, 'boot_id': a.B, 'ok': True}
    event.update(over)
    return event


def abort(now, seq=6):
    return a.at(a.rx(a.ABORT, b'\x02', run=0, seq=seq), now)


class SelftestExpiry(unittest.TestCase):
    def test_equality_boundary_enters_fault_immediately(self):
        before, result = apply(selftest(), tick(5999))
        self.assertEqual((before['run_state'], result['due']), ('RS_SELFTEST', []))
        state, result = apply(before, tick(6000))
        self.assertEqual(result['due'], ['SELFTEST_EXPIRY'])
        self.assertEqual(state['run_state'], 'RS_FAULT')      # old model: RS_ABORTING
        self.assertIsNone(state['selftest_overall'])
        self.assertEqual(state['cancellation'], a.selftest_cancel('st', 6000))
        self.assertEqual(state['operation_token'], 'st')
        self.assertTrue(state['work_active'])
        self.assertEqual(state['counters'], {'accepted': 5, DEADLINE: 1})

    def test_stale_pass_is_invalidated(self):
        # A retained PASS value in an unfinished selftest snapshot is not trusted.
        state, _ = apply(selftest(selftest_overall=1), tick(6000))
        self.assertIsNone(state['selftest_overall'])

    def test_direct_completion_at_deadline_is_late(self):
        event = {'kind': 'selftest_done', 'now_ms': 6000, 'operation_token': 'st',
                 'session_id': a.S, 'boot_id': a.B, 'request_seq': 5, 'overall': 1,
                 'attempted': 4, 'passed': 4, 'detail_flags': 0}
        state, result = apply(selftest(), event)
        self.assertEqual(result, {'accepted': False, 'action': 'expiry_first',
                                  'due': ['SELFTEST_EXPIRY']})
        self.assertEqual(state['run_state'], 'RS_FAULT')
        self.assertIsNone(state['tx_pending'])
        self.assertEqual(state['tx_seq'], 7)

    def test_expiry_during_explicit_abort_emits_no_aborted(self):
        # ABORT at 5500: its own 1000 ms budget (6500) is not yet due at 6000.
        state, result = apply(selftest(), abort(5500))
        self.assertEqual(result['action'], 'request_cancel')
        state, result = apply(state, tick(6000))
        self.assertEqual(result['due'], ['SELFTEST_EXPIRY'])
        self.assertEqual(state['run_state'], 'RS_FAULT')
        self.assertEqual(state['cancellation'], a.selftest_cancel('st', 5500, 6, 2))
        kept, result = apply(state, st_cancel(6100, token='other', request_seq=6))
        self.assertEqual(result['action'], 'late_or_wrong_cancel')
        self.assertEqual(kept['cancellation'], state['cancellation'])
        done, result = apply(kept, st_cancel(6200, request_seq=6))
        # Old model prepared ABORTED here because the ABORT budget was not due.
        self.assertEqual(result, {'accepted': False, 'action': 'cancelled_without_response'})
        self.assertEqual(done['run_state'], 'RS_FAULT')
        self.assertIsNone(done['tx_pending'])
        self.assertEqual((done['tx_seq'], done['tx_generation']), (7, 6))
        self.assertFalse(done['work_active'])

    def test_timely_explicit_abort_unchanged(self):
        state, _ = apply(selftest(), abort(4500))
        state, result = apply(state, st_cancel(4600, request_seq=6))
        self.assertEqual(result, {'accepted': True, 'action': 'prepare_aborted'})
        self.assertEqual(state['run_state'], 'RS_COMPLETING')
        self.assertEqual(state['tx_pending']['response']['type_name'], 'ABORTED')
        self.assertEqual(state['tx_pending']['release_to'], 'RS_SESSION')

    def test_counted_once_and_cancel_deadline_separately(self):
        state, _ = apply(selftest(), tick(6000))
        for now in (6001, 6999):
            state, result = apply(state, tick(now))
            self.assertEqual(result['due'], [])
        state, result = apply(state, tick(7000))           # never-arriving callback
        self.assertEqual(result['due'], ['ABORT_DEADLINE'])
        state, result = apply(state, tick(8000))
        self.assertEqual(result['due'], [])
        self.assertEqual(state['counters'], {'accepted': 5, DEADLINE: 2})
        self.assertTrue(state['cancellation']['expired'])
        done, result = apply(state, st_cancel(9000))
        self.assertEqual(result['action'], 'cancelled_without_response')
        self.assertEqual(done['run_state'], 'RS_FAULT')

    def test_simultaneous_expiries_saturate(self):
        start = selftest(now_ms=4500, counters={'accepted': 5, DEADLINE: 0xFFFFFFFE},
                         partial_frame={'age_start_ms': 4000})
        state, _ = apply(start, abort(5000))
        state, result = apply(state, tick(6000))
        self.assertEqual(result['due'], ['PARTIAL_FRAME_EXPIRY', 'SELFTEST_EXPIRY', 'ABORT_DEADLINE'])
        self.assertEqual(state['counters'][DEADLINE], 0xFFFFFFFF)
        self.assertEqual(state['counters']['partial_expiry'], 1)
        self.assertIsNone(state['partial_frame'])
        self.assertEqual(state['run_state'], 'RS_FAULT')

    def test_no_same_session_blind_retry(self):
        state, _ = apply(selftest(), tick(6000))
        state, _ = apply(state, st_cancel(6100))
        retry, result = apply(state, a.at(a.rx(a.SELFTEST_REQ, b'', seq=6, token='again'), 6200))
        self.assertFalse(result['accepted'])
        self.assertEqual(result['local_class'], 'TE_STATE')
        self.assertIsNone(retry['operation'])
        self.assertEqual(retry['run_state'], 'RS_FAULT')


class EpochLoss(unittest.TestCase):
    def test_bound_loss_captures_old_identity_then_clears_binding(self):
        state, result = apply(running(tx_pending=pending_tx()), lost(200))
        self.assertEqual(result, {'accepted': False, 'action': 'epoch_lost',
                                  'due': ['EPOCH_UNAVAILABLE']})
        self.assertFalse(state['epoch_valid'])
        self.assertEqual((state['bound_session_id'], state['boot_id']), (0, a.B))
        self.assertEqual(state['run_state'], 'RS_FAULT')
        self.assertEqual(state['cancellation']['session_id'], a.S)
        self.assertEqual(state['cancellation']['start_ms'], 200)
        self.assertEqual(state['tx_pending'], pending_tx())
        self.assertEqual(state['counters'], {'accepted': 4, RESOURCE: 1})
        for event in (lost(300), tick(400), lost(500)):
            state, result = apply(state, event)
            self.assertEqual(result['due'], [])
        self.assertEqual(state['counters'], {'accepted': 4, RESOURCE: 1})

    def test_unbound_loss_counts_nothing_and_hello_is_local_resource(self):
        state, result = apply(a.base(), lost(10))
        self.assertEqual(result['due'], [])
        self.assertFalse(state['epoch_valid'])
        self.assertEqual(state['counters'], {})
        hello = a.at(a.rx(a.HELLO, a.hello_payload(), boot=0, seq=1), 20)
        state, result = apply(state, hello)
        self.assertEqual(result, {'accepted': False, 'action': 'none', 'local_class': 'TE_RESOURCE'})
        self.assertEqual(state['counters'], {RESOURCE: 1})
        self.assertEqual((state['bound_session_id'], state['tx_pending'], state['last_rx_seq']), (0, None, 0))
        self.assertEqual(state['tx_generation'], 0)

    def test_event_cannot_invent_identity(self):
        for extra in ({'boot_id': 7}, {'new_boot_id': 7}, {'epoch_valid': True}):
            with self.subTest(extra=extra):
                with self.assertRaises(m.ModelError):
                    apply(running(), dict(lost(200), **extra))

    def test_owner_cleanup_is_independent_and_exact(self):
        start, _ = apply(running(tx_pending=pending_tx()), lost(200))
        wrong = (tx_done(210, session_id=0), tx_done(210, token=8),
                 run_cancel(210, session_id=0), run_cancel(210, operation_token='x'))
        for event in wrong:
            with self.subTest(wrong=event):
                state, result = apply(start, event)
                self.assertIn(result['action'], ('late_or_wrong_tx', 'late_or_wrong_cancel'))
                self.assertEqual(state, dict(start, now_ms=210))
        for order in ((tx_done, run_cancel), (run_cancel, tx_done)):
            with self.subTest(order=[f.__name__ for f in order]):
                state, first = apply(start, order[0](210))
                self.assertTrue(state['work_active'])
                state, second = apply(state, order[1](220))
                actions = {first['action'], second['action']}
                self.assertEqual(actions, {'expired_tx_released', 'cancelled_without_response'})
                self.assertFalse(first['accepted'] or second['accepted'])
                self.assertEqual((state['run_state'], state['work_active']), ('RS_FAULT', False))
                self.assertIsNone(state['tx_pending'])
                self.assertEqual((state['tx_seq'], state['tx_generation']), (10, 9))

    def test_expired_tx_released_name_is_not_deadline_proof(self):
        state, _ = apply(running(tx_pending=pending_tx()), lost(200))
        self.assertFalse(state['tx_pending']['expired'])
        self.assertNotIn('TX_DEADLINE', state['expired_conditions'])
        state, result = apply(state, tx_done(210))
        self.assertEqual(result, {'accepted': False, 'action': 'expired_tx_released'})

    def test_epoch_loss_wins_simultaneous_selftest_expiry(self):
        start = selftest(counters={'accepted': 5, DEADLINE: 0xFFFFFFFF, RESOURCE: 0xFFFFFFFE})
        state, result = apply(start, lost(6000))
        self.assertEqual(result['due'], ['EPOCH_UNAVAILABLE', 'SELFTEST_EXPIRY'])
        self.assertEqual(state['counters'], {'accepted': 5, DEADLINE: 0xFFFFFFFF, RESOURCE: 0xFFFFFFFF})
        self.assertEqual(state['bound_session_id'], 0)
        self.assertEqual(state['cancellation']['session_id'], a.S)
        self.assertEqual(state['run_state'], 'RS_FAULT')

    def test_pending_explicit_abort_cannot_answer_after_loss(self):
        state, _ = apply(selftest(), abort(4500))
        state, _ = apply(state, lost(4600))
        state, result = apply(state, st_cancel(4700, request_seq=6))
        self.assertEqual(result['action'], 'cancelled_without_response')
        self.assertIsNone(state['tx_pending'])
        self.assertEqual((state['tx_seq'], state['tx_generation']), (7, 6))

    def test_late_completions_after_loss_do_not_succeed(self):
        state, _ = apply(running(), lost(200))
        conversion = dict(kind='conversion_done', now_ms=210, operation_token='run',
                          session_id=a.S, boot_id=a.B, request_seq=4, channel_index=0,
                          raw_code=100, config_readback=0xC383, driver_status=0,
                          t_start_us=1000, t_ready_us=1040, t_result_us=1080)
        after, result = apply(state, conversion)
        self.assertFalse(result['accepted'])
        self.assertEqual(after['samples'], [])
        self.assertIsNone(after['tx_pending'])


class Corpus(unittest.TestCase):
    def test_old_device_flows_unchanged(self):
        checked = json.loads((ROOT / 'state-device-flow-vectors-v1.json').read_text(encoding='utf-8'))
        old = json.loads(json.dumps(a.old_flows(), sort_keys=True))
        self.assertEqual(len(old), 16)
        self.assertEqual(checked['flows'][:16], old)

    def test_old33_checked_in_flows_still_pass(self):
        total = 0
        for name in ('state-host-flow-vectors-v1.json', 'state-device-flow-vectors-v1.json'):
            corpus = json.loads((ROOT / name).read_text(encoding='utf-8'))
            # This regression checks the original33; batch23 separately pins
            # the unchanged first17 host objects and evaluates all additions.
            flows = corpus['flows'][:16] if 'device' in name else corpus['flows'][:17]
            total += len(flows)
            checks, failures = ev.run(dict(corpus, flows=flows))
            self.assertGreater(checks, 0)
            self.assertEqual(failures, [], name)
        self.assertEqual(total, 33)

    def test_batch19_authored_flows_pass(self):
        flows = json.loads(json.dumps(a.batch19_flows(), sort_keys=True))
        self.assertEqual(len(flows), 5)
        checks, failures = ev.run({'flows': flows})
        self.assertGreater(checks, 0)
        self.assertEqual(failures, [])


if __name__ == '__main__':
    unittest.main(verbosity=2)
