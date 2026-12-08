#!/usr/bin/env python3
"""Independent D46 STATS snapshot assertions; synthetic reference evidence only.

Expected snapshots are written here from protocol sections 9.6, 10.1, 11.4.1
and 12.1-12.3 and docs/dispatch-T03A-R2-batch20.md, never captured from model
execution.  Payload bytes come from author_device_flows.stats_payload, whose
counter order is transcribed from the section 12.1 table, not from derive.

`--model PATH` loads a preserved model.  `--negative-control` then classifies
the run instead of reporting ordinary pass/fail: it exits 0 only when EXACTLY
the tests in DEFECT fail with the expected overflow text (six direct ValueErrors
and one flow assertion wrapping the nested ValueError), every other test passes,
and at least one test ran.  An import error,
zero tests, an unrelated failure or a clean pass all exit nonzero.
"""
import importlib.util
import json
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import author_device_flows as a  # noqa: E402
import evaluate_flows as ev  # noqa: E402
import state_model as m  # noqa: E402

NEGATIVE = '--negative-control' in sys.argv
if NEGATIVE:
    sys.argv.remove('--negative-control')
MODEL_PATH = None
if '--model' in sys.argv:
    i = sys.argv.index('--model')
    MODEL_PATH = Path(sys.argv[i + 1]).resolve()
    del sys.argv[i:i + 2]
    try:
        spec = importlib.util.spec_from_file_location('boundary_model', MODEL_PATH)
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
    except Exception as exc:  # an import failure is never a reproduced defect
        print(f'NEGATIVE_CONTROL: IMPORT_FAILED {type(exc).__name__}: {exc}')
        raise SystemExit(2)
    ev.state_model = m

ROOT = Path(__file__).resolve().parents[1]
MAX = 0xFFFFFFFF
RESOURCE, STATE, DEADLINE = 'rejected_TE_RESOURCE', 'rejected_TE_STATE', 'rejected_TE_DEADLINE'
OVERFLOW = 'u32 out of range: 4294967296'

# Tests that the pre-D46 model must fail, with the exact message it must raise.
DEFECT = {
    'test_fresh_stats_at_uint32_max_saturates': OVERFLOW,
    'test_own_gap_saturates_sequence_gaps': OVERFLOW,
    'test_all_counters_saturated': OVERFLOW,
    'test_invalid_counter_value_is_model_error': 'u32 out of range: 4294967297',
    'test_legacy_apply_device_saturates': OVERFLOW,
    'test_saturated_accepted_reservation_failure': OVERFLOW,
    'test_batch20_saturated_flow_passes': OVERFLOW,
}

BATCH20_IDS = [
    'device/stats_snapshot_cut_duplicate_replay_tx_deadline_fault_serve',
    'device/stats_saturated_accepted_fresh_request_and_cached_duplicate',
    'device/stats_reservation_failure_keeps_accepted_and_cache',
    'device/stats_refused_while_running_and_aborting_no_liveness_renewal',
]


def apply(state, event):
    return m.r2_apply_device(state, event)


def session(**over):
    state = a.base(run_state='RS_SESSION', now_ms=1000, bound_session_id=a.S,
                   last_rx_seq=4, tx_seq=5, tx_generation=4, counters={'accepted': 4})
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


def stats_tx(reply, payload, release, seq, now, token):
    return a.tx('STATS_RESULT', reply, payload, 'STATS_RESULT', release, seq, now, now, 1000, token)


def tx_done(now, seq, token, **over):
    event = {'kind': 'tx_done', 'now_ms': now, 'seq': seq, 'token': token,
             'session_id': a.S, 'boot_id': a.B, 'ok': True}
    event.update(over)
    return event


def legacy_state(counters):
    """A single-event (non-R2) device state: no tx_generation key."""
    return {'run_state': 'RS_SESSION', 'work_active': False, 'epoch_valid': True,
            'bound_session_id': a.S, 'boot_id': a.B, 'last_rx_seq': 4, 'cache': None,
            'counters': counters, 'tx_seq': 5, 'selftest_overall': None}


def legacy_expected(payload):
    return {'accepted': True, 'local_class': None, 'local_detail': None,
            'wire_response': {'type_name': 'STATS_RESULT', 'reply_to_seq': 5,
                              'payload_hex': payload},
            'session_action': 'none', 'counters': {'accepted': 1},
            'next_run_state': 'RS_SESSION', 'tx_seq_after': 6}


class Snapshot(unittest.TestCase):
    def test_nonsaturated_snapshot_includes_own_acceptance_and_gap(self):
        start = session(counters={'accepted': 4, STATE: 2, 'sequence_gaps': 1})
        state, result = apply(start, a.stats(6, 1000))
        want = {'accepted': 5, STATE: 2, 'sequence_gaps': 2}
        self.assertEqual(result, {'accepted': True, 'action': 'none', 'local_class': None})
        self.assertEqual(state['counters'], want)
        self.assertEqual(state['tx_pending'],
                         stats_tx(6, a.stats_payload(want), 'RS_SESSION', 5, 1000, 5))
        self.assertEqual(state['cache']['response']['payload_hex'], a.stats_payload(want))
        self.assertEqual(len(bytes.fromhex(a.stats_payload(want))), 72)

    def test_fresh_stats_at_uint32_max_saturates(self):
        start = session(counters={'accepted': MAX, STATE: 3})
        state, result = apply(start, a.stats(5, 1000))
        want = {'accepted': MAX, STATE: 3}
        self.assertEqual(result, {'accepted': True, 'action': 'none', 'local_class': None})
        self.assertEqual(state['counters'], want)
        self.assertEqual(state['tx_pending'],
                         stats_tx(5, a.stats_payload(want), 'RS_SESSION', 5, 1000, 5))
        self.assertEqual((state['tx_seq'], state['tx_generation'], state['last_rx_seq']), (6, 5, 5))

    def test_own_gap_saturates_sequence_gaps(self):
        start = session(counters={'accepted': 5, 'sequence_gaps': MAX - 1})
        state, _ = apply(start, a.stats(7, 1000))           # seq 5 and 6 missing
        want = {'accepted': 6, 'sequence_gaps': MAX}
        self.assertEqual(state['counters'], want)
        self.assertEqual(state['tx_pending']['response']['payload_hex'], a.stats_payload(want))

    def test_all_counters_saturated(self):
        full = {name: MAX for name in a.STATS_ORDER}
        state, result = apply(session(run_state='RS_READY', selftest_overall=1,
                                      counters=dict(full)), a.stats(7, 1000))
        self.assertTrue(result['accepted'])
        self.assertEqual(state['counters'], full)
        self.assertEqual(state['tx_pending']['response']['payload_hex'], 'ff' * 72)

    def test_invalid_counter_value_is_model_error(self):
        # A value outside u32 is a corrupt state, not a saturated count: it is
        # neither clamped into a plausible snapshot nor wrapped.
        with self.assertRaises(m.ModelError):
            apply(session(counters={'accepted': MAX + 1}), a.stats(5, 1000))


class Legacy(unittest.TestCase):
    def event(self):
        return a.stats(5, 1000)

    def test_legacy_nonsaturated_output_unchanged(self):
        counters = {'accepted': 4, STATE: 2}
        got = m.apply_device(legacy_state(counters), self.event())
        self.assertEqual(got, legacy_expected(a.stats_payload({'accepted': 5, STATE: 2})))
        self.assertEqual(counters, {'accepted': 4, STATE: 2})      # caller state untouched

    def test_legacy_apply_device_saturates(self):
        got = m.apply_device(legacy_state({'accepted': MAX, 'duplicate': 9}), self.event())
        self.assertEqual(got, legacy_expected(a.stats_payload({'accepted': MAX, 'duplicate': 9})))


class Reservation(unittest.TestCase):
    def cached(self):
        return {'request_logical_hex': a.stats(3, 0)['logical_hex'],
                'response': {'type_name': 'STATS_RESULT', 'reply_to_seq': 3,
                             'payload_hex': a.stats_payload({'accepted': 3}), 'seq': 3}}

    def check_failed(self, start, counters_after):
        state, result = apply(start, a.stats(start['last_rx_seq'] + 1, 1100))
        self.assertEqual(result, {'accepted': False, 'local_class': 'TE_RESOURCE',
                                  'action': 'response_capacity_exhausted'})
        self.assertEqual(state, dict(start, now_ms=1100, run_state='RS_FAULT',
                                     last_rx_seq=start['last_rx_seq'] + 1,
                                     counters=counters_after))
        return state

    def test_generation_exhaustion_keeps_accepted_and_cache(self):
        start = session(last_rx_seq=3, tx_seq=4, tx_generation=MAX,
                        counters={'accepted': 3}, cache=self.cached())
        self.check_failed(start, {'accepted': 3, RESOURCE: 1})

    def test_sequence_exhaustion_keeps_accepted_and_cache(self):
        start = session(last_rx_seq=3, tx_seq=65536, tx_generation=70000,
                        counters={'accepted': 3}, cache=self.cached())
        self.check_failed(start, {'accepted': 3, RESOURCE: 1})

    def test_saturated_accepted_reservation_failure(self):
        start = session(last_rx_seq=3, tx_seq=4, tx_generation=MAX,
                        counters={'accepted': MAX, RESOURCE: MAX}, cache=self.cached())
        self.check_failed(start, {'accepted': MAX, RESOURCE: MAX})

    def test_failed_request_retry_is_replay_not_duplicate(self):
        start = session(last_rx_seq=3, tx_seq=4, tx_generation=MAX,
                        counters={'accepted': 3}, cache=self.cached())
        failed = self.check_failed(start, {'accepted': 3, RESOURCE: 1})
        state, result = apply(failed, a.stats(4, 1200))
        self.assertEqual(result, {'accepted': False, 'action': 'none', 'local_class': 'TE_SEQUENCE'})
        self.assertEqual(state['counters'], {'accepted': 3, RESOURCE: 1, 'replay': 1,
                                             'rejected_TE_SEQUENCE': 1})
        self.assertNotIn('duplicate', state['counters'])
        self.assertEqual(state['cache'], self.cached())


class Duplicate(unittest.TestCase):
    def served(self, counters=None):
        state, _ = apply(session(counters=counters or {'accepted': 4}), a.stats(5, 1000))
        state, result = apply(state, tx_done(1010, 5, 5))
        self.assertEqual(result['action'], 'tx_released')
        return state

    def test_replays_cached_payload_after_counters_change(self):
        state = self.served()
        original = state['cache']['response']
        state, _ = apply(state, a.stats(2, 1100))              # replay changes counters
        self.assertEqual(state['counters'], {'accepted': 5, 'replay': 1, 'rejected_TE_SEQUENCE': 1})
        dup, result = apply(state, a.stats(5, 1200))
        self.assertEqual(result, {'accepted': False, 'action': 'none', 'local_class': None})
        self.assertEqual(dup['counters'], {'accepted': 5, 'replay': 1,
                                           'rejected_TE_SEQUENCE': 1, 'duplicate': 1})
        # Payload is the cached accepted-5 snapshot, not the newer counter set.
        self.assertEqual(dup['tx_pending'],
                         stats_tx(5, a.stats_payload({'accepted': 5}), 'RS_SESSION', 5, 1200, 6))
        self.assertEqual((dup['tx_seq'], dup['tx_generation']), (6, 6))
        self.assertEqual(dup['cache']['response'], original)
        self.assertEqual(dup['last_rx_seq'], 5)

    def test_saturated_duplicate_counter_replays_payload(self):
        state = self.served({'accepted': 4, 'duplicate': MAX})
        dup, _ = apply(state, a.stats(5, 1200))
        self.assertEqual(dup['counters'], {'accepted': 5, 'duplicate': MAX})
        self.assertEqual(dup['tx_pending']['response']['payload_hex'],
                         a.stats_payload({'accepted': 5, 'duplicate': MAX}))

    def test_duplicate_while_tx_owned_counts_resource_keeps_owner(self):
        state, _ = apply(session(), a.stats(5, 1000))
        owner = state['tx_pending']
        dup, result = apply(state, a.stats(5, 1100))
        self.assertFalse(result['accepted'])
        self.assertEqual(dup['tx_pending'], owner)
        self.assertEqual(dup['counters'], {'accepted': 5, 'duplicate': 1, RESOURCE: 1})
        self.assertEqual((dup['tx_seq'], dup['tx_generation']), (6, 5))


class Eligibility(unittest.TestCase):
    """Section 12.3 state matrix; STATS is never a hidden run/selftest poll."""

    KEEP = ('run_state', 'operation', 'operation_token', 'last_owner_hb_ms', 'samples',
            'cancellation', 'cache', 'selftest_overall', 'active_run_id', 'admit_seq',
            'selftest_req_seq', 'selftest_start_ms', 'run_start_ms')

    def test_quiescent_bound_states_serve(self):
        for name, start in (('SESSION', session()),
                            ('READY', session(run_state='RS_READY', selftest_overall=1)),
                            ('FAULT', session(run_state='RS_FAULT'))):
            with self.subTest(state=name):
                state, result = apply(start, a.stats(5, 1000))
                self.assertTrue(result['accepted'])
                self.assertEqual(state['run_state'], start['run_state'])
                self.assertEqual(state['counters'], {'accepted': 5})
                self.assertEqual(state['tx_pending'],
                                 stats_tx(5, a.stats_payload({'accepted': 5}),
                                          start['run_state'], 5, 1000, 5))

    def busy_states(self):
        sess_tx = session(work_active=True, tx_pending=stats_tx(
            4, a.stats_payload({'accepted': 4}), 'RS_SESSION', 4, 1000, 4))
        run = running()
        aborting, r = apply(running(), a.at(a.rx(a.ABORT, b'\x02', run=a.R, seq=5), 150))
        assert r['action'] == 'request_cancel', r
        selftest = a.selftest_start('st', 1000, 5, 7)
        completing, r = apply(selftest, {
            'kind': 'selftest_done', 'now_ms': 1050, 'operation_token': 'st',
            'session_id': a.S, 'boot_id': a.B, 'request_seq': 5, 'overall': 1,
            'attempted': 4, 'passed': 4, 'detail_flags': 0})
        assert r['action'] == 'prepare_selftest_result', r
        fault, _ = apply(session(), a.stats(5, 1000))
        fault, r = apply(fault, {'kind': 'tick', 'now_ms': 2000})    # TX equality deadline
        assert r['due'] == ['TX_DEADLINE'] and fault['run_state'] == 'RS_FAULT', r
        return [('SESSION+tx', sess_tx), ('RUNNING', run), ('ABORTING', aborting),
                ('SELFTEST', selftest), ('COMPLETING', completing), ('FAULT+tx', fault)]

    def test_busy_states_refuse_without_acceptance_or_renewal(self):
        for name, start in self.busy_states():
            with self.subTest(state=name):
                seq = start['last_rx_seq'] + 1
                now = start['now_ms'] + 10
                state, result = apply(start, a.stats(seq, now))
                self.assertEqual(result, {'accepted': False, 'action': 'none', 'local_class': 'TE_STATE'})
                self.assertEqual(state['counters'].get('accepted'), start['counters'].get('accepted'))
                self.assertEqual(state['counters'].get(STATE, 0), start['counters'].get(STATE, 0) + 1)
                for key in self.KEEP:
                    self.assertEqual(state[key], start[key], key)
                self.assertEqual(state['last_rx_seq'], seq)
                if start['tx_pending'] is None:
                    self.assertEqual(state['tx_pending'], a.tx(
                        'ERROR', seq, a.error_payload(8, 2, a.STATS_REQ, seq), 'ERROR',
                        start['run_state'], start['tx_seq'], now, now, 1000,
                        start['tx_generation'] + 1))
                else:
                    self.assertEqual(state['tx_pending'], start['tx_pending'])
                    self.assertEqual(state['counters'].get(RESOURCE, 0),
                                     start['counters'].get(RESOURCE, 0) + 1)

    def test_run_heartbeat_deadline_not_renewed_by_stats(self):
        state, _ = apply(running(), a.stats(5, 2000))
        state, _ = apply(state, tx_done(2100, 10, 10))
        state, result = apply(state, {'kind': 'tick', 'now_ms': 3100})
        self.assertEqual(result['due'], ['HOST_LOSS'])
        self.assertEqual(state['run_state'], 'RS_ABORTING')

    def test_unbound_idle_is_silent_local_state(self):
        state, result = apply(a.base(), a.stats(1, 10))
        self.assertEqual(result, {'accepted': False, 'action': 'none', 'local_class': 'TE_STATE'})
        self.assertEqual(state, dict(a.base(), now_ms=10, counters={STATE: 1}))

    def test_invalid_epoch_emits_no_frame(self):
        start, _ = apply(session(), {'kind': 'epoch_lost', 'now_ms': 1000})
        state, result = apply(start, a.stats(5, 1100))
        self.assertFalse(result['accepted'])
        self.assertIsNone(state['tx_pending'])
        self.assertEqual((state['tx_seq'], state['tx_generation']), (5, 4))
        self.assertEqual(state['counters']['accepted'], 4)
        self.assertEqual(state['cache'], start['cache'])

    def test_nonzero_run_id_is_identity_before_state(self):
        # Validation order: run identity (step 7) precedes state legality (step 8).
        for name, start in (('SESSION', session()), ('RUNNING', running())):
            with self.subTest(state=name):
                seq = start['last_rx_seq'] + 1
                state, result = apply(start, a.at(a.rx(a.STATS_REQ, b'', run=a.R, seq=seq), 1000))
                self.assertEqual(result['local_class'], 'TE_IDENTITY')
                error = bytes.fromhex(state['tx_pending']['response']['payload_hex'])
                self.assertEqual(state['tx_pending']['response']['type_name'], 'ERROR')
                # class TE_IDENTITY (0x06), offending STATS_REQ, offending seq.
                self.assertEqual((error[0], error[2], int.from_bytes(error[4:6], 'big')),
                                 (6, a.STATS_REQ, seq))
                self.assertEqual(state['counters'].get('accepted'), start['counters']['accepted'])


class TxOwnership(unittest.TestCase):
    def served(self):
        state, _ = apply(session(), a.stats(5, 1000))
        return state

    def test_release_before_and_at_deadline(self):
        state, result = apply(self.served(), tx_done(1999, 5, 5))
        self.assertEqual(result, {'accepted': True, 'action': 'tx_released'})
        self.assertEqual((state['run_state'], state['work_active']), ('RS_SESSION', False))
        state, result = apply(self.served(), tx_done(2000, 5, 5))    # equality: expiry first
        self.assertEqual(result, {'accepted': False, 'action': 'expired_tx_released'})
        self.assertEqual(state['run_state'], 'RS_FAULT')
        self.assertEqual(state['expired_conditions'], ['TX_DEADLINE'])
        self.assertEqual(state['counters'], {'accepted': 5, DEADLINE: 1})
        self.assertIsNone(state['tx_pending'])

    def test_wrong_owner_release_retains_ownership(self):
        start = self.served()
        for over in ({'seq': 4}, {'token': 4}, {'session_id': 0}, {'boot_id': 0}):
            with self.subTest(wrong=over):
                event = tx_done(1500, 5, 5)
                event.update(over)
                state, result = apply(start, event)
                self.assertEqual(result, {'accepted': False, 'action': 'late_or_wrong_tx'})
                self.assertEqual(state, dict(start, now_ms=1500))

    def test_failed_transmission_faults(self):
        state, result = apply(self.served(), tx_done(1500, 5, 5, ok=False))
        self.assertEqual(result, {'accepted': False, 'action': 'tx_failed'})
        self.assertEqual((state['run_state'], state['tx_pending']), ('RS_FAULT', None))
        self.assertEqual(state['counters'], {'accepted': 5})


class Corpus(unittest.TestCase):
    def load(self, name):
        return json.loads((ROOT / name).read_text(encoding='utf-8'))

    def run_flows(self, flows):
        checks, failures = ev.run({'flows': json.loads(json.dumps(flows, sort_keys=True))})
        if failures:
            self.fail('\n'.join(failures))
        self.assertGreater(checks, 0)

    def test_old_21_device_flows_unchanged(self):
        checked = self.load('state-device-flow-vectors-v1.json')['flows']
        old = json.loads(json.dumps(a.old_flows() + a.batch19_flows(), sort_keys=True))
        self.assertEqual(len(old), 21)
        self.assertEqual(checked[:21], old)

    def test_old_38_checked_in_flows_pass(self):
        # Preserve the historical38 subset as the host corpus grows. The
        # batch23 gate pins old17 objects and evaluates the complete corpus.
        host = self.load('state-host-flow-vectors-v1.json')['flows'][:17]
        device = self.load('state-device-flow-vectors-v1.json')['flows'][:21]
        self.assertEqual((len(host), len(device)), (17, 21))
        self.run_flows(host)
        self.run_flows(device)

    def test_batch20_ids(self):
        self.assertEqual([f['id'] for f in a.batch20_flows()], BATCH20_IDS)

    def test_batch20_nonsaturated_flows_pass(self):
        flows = [f for f in a.batch20_flows() if 'saturated' not in f['id']]
        self.assertEqual(len(flows), 3)
        self.run_flows(flows)

    def test_batch20_saturated_flow_passes(self):
        flows = [f for f in a.batch20_flows() if 'saturated' in f['id']]
        self.assertEqual(len(flows), 1)
        self.run_flows(flows)


def _name(test):
    return getattr(test, 'test_case', test)._testMethodName


def negative_control() -> int:
    suite = unittest.defaultTestLoader.loadTestsFromModule(sys.modules[__name__])
    result = unittest.TestResult()
    suite.run(result)
    bad = {}
    for test, text in result.failures + result.errors:
        bad.setdefault(_name(test), []).append(text)
    print(f'NEGATIVE_CONTROL: model={MODEL_PATH or "current state_model"} '
          f'tests_run={result.testsRun} failing={sorted(bad)}')
    problems = []
    if result.testsRun == 0:
        problems.append('zero tests ran')
    if result.skipped:
        problems.append(f'{len(result.skipped)} skipped')
    if unexpected := sorted(set(bad) - set(DEFECT)):
        problems.append(f'unrelated failures {unexpected}')
    if missing := sorted(set(DEFECT) - set(bad)):
        problems.append(f'defect tests passed {missing}')
    for name, texts in bad.items():
        marker = DEFECT.get(name)
        if marker and not all('ValueError' in t and marker in t for t in texts):
            problems.append(f'{name}: failure is not ValueError "{marker}"')
    for name, texts in sorted(bad.items()):
        print(f'--- {name}\n' + texts[0].strip().splitlines()[-1])
    if problems:
        print('NEGATIVE_CONTROL: DEFECT_NOT_REPRODUCED ' + '; '.join(problems))
        return 1
    print(f'NEGATIVE_CONTROL: SATURATION_DEFECT_REPRODUCED '
          f'defect_failures={len(bad)} other_failures=0')
    return 0


if __name__ == '__main__':
    if NEGATIVE:
        raise SystemExit(negative_control())
    unittest.main(verbosity=2)
