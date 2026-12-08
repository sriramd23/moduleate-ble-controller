#!/usr/bin/env python3
"""Batch23/R2 synthetic checks: a timely selftest ABORTED retires the cancelled
host SELFTEST_REQ, keeps unrelated requests, and changes nothing else.

Usage:
    python batch23_checks.py
    python batch23_checks.py --model PATH [--negative-control]

With --negative-control the run succeeds (exit 0) only if exactly the named
stale-selftest-request tests fail, each with its named marker, and nothing
errors or is skipped.  A model that cannot be loaded exits 2 and never counts
as a reproduction.  Expected states come from the independently authored
batch23 host flows or are written literally here; none is derived by
executing the model under test.
"""
import copy
import importlib.util
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import author_host_flows as a
d = a.d

negative = '--negative-control' in sys.argv
if negative:
    sys.argv.remove('--negative-control')
model_label = 'current'
try:
    if '--model' in sys.argv:
        index = sys.argv.index('--model')
        path = Path(sys.argv[index + 1]).resolve()
        model_label = str(path)
        del sys.argv[index:index + 2]
        spec = importlib.util.spec_from_file_location('r2_comparison_model', path)
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
    else:
        import state_model as m
    for name in ('r2_apply_host', 'r2_host_state', 'ModelError'):
        if not hasattr(m, name):
            raise ImportError(f'model lacks {name}')
except Exception as exc:
    print(f'NEGATIVE_CONTROL: IMPORT_FAILED {type(exc).__name__}: {exc}')
    raise SystemExit(2)

STALE = 'R2_STALE_SELFTEST_REQUEST'
# Named R2 defect tests; each must fail with STALE on the pre-batch23 model.
DEFECT = {'test_timely_aborted_retires_cancelled_selftest': STALE,
          'test_fresh_selftest_request_owned_after_cancellation': STALE,
          'test_no_stale_teardown_at_old_deadline': STALE,
          'test_heartbeat_retained_after_cancellation': STALE,
          'test_late_original_result_rejected_after_retry': STALE,
          'test_aborted_just_before_original_deadline_retires_request': STALE,
          'test_batch23_flows_complete_state': STALE}

FLOWS = {flow['id']: flow for flow in a.batch23_flows()}
CANCEL = FLOWS['host/r2_selftest_cancel_then_retry_past_old_deadline']
HEARTBEAT = FLOWS['host/r2_selftest_cancel_retains_unrelated_heartbeat']
PASS_PAYLOAD = d.pl_selftest_result(d.ST_PASS, 4, 4, 0)


def expected(flow, number):
    """Authored complete snapshot after 1-based step `number`."""
    return copy.deepcopy(flow['steps'][number - 1]['expect_state'])


def event(flow, number):
    return copy.deepcopy(flow['steps'][number - 1]['event'])


def run(flow, upto):
    state, observed = copy.deepcopy(flow['start']), None
    for item in flow['steps'][:upto]:
        state, observed = m.r2_apply_host(state, item['event'])
    return state, observed


def stale(state, seq):
    return [p for p in state['pending']
            if p['type'] == d.SELFTEST_REQ and p['seq'] == seq]


def late_abort_start():
    """Literal state: SELFTEST_REQ 1 at t=0, scoped ABORT 2 at t=4500."""
    return a.host(phase='SELFTEST_PENDING', run_id=0, admit_seq=0,
                  selftest_overall=None, now_ms=4500, tx_seq=3,
                  pending=[a.pending(d.SELFTEST_REQ, 1, 0),
                           a.pending(d.ABORT, 2, 4500, target_run_id=0,
                                     reason_code=7)])


def teardown(start, now, **delta):
    """Literal section 10.6 teardown from SELFTEST_PENDING (no run outcome)."""
    return dict(start, now_ms=now, phase='RECOVERING', pending=[], samples=[],
                selftest_overall=None, outbound_quiescent_ms=None,
                counters=a.counters(start, **delta))


class R2SelftestCleanupChecks(unittest.TestCase):
    def no_stale(self, state, seq, where):
        self.assertFalse(stale(state, seq),
                         f'{STALE}: cancelled SELFTEST_REQ {seq} still pending {where}')

    # --- named R2 defect tests -------------------------------------------
    def test_timely_aborted_retires_cancelled_selftest(self):
        result, observed = m.r2_apply_host(expected(CANCEL, 2), event(CANCEL, 3))
        self.no_stale(result, 1, 'after timely ABORTED')
        self.assertEqual(observed, {'accepted': True, 'action': 'selftest_cancelled'})
        self.assertEqual(result, expected(CANCEL, 3))
        # Cancellation creates no PASS, run, outcome or sample.
        self.assertEqual((result['selftest_overall'], result['run_id'],
                          result['run_outcome'], result['samples']),
                         (None, 0, None, []))

    def test_fresh_selftest_request_owned_after_cancellation(self):
        state, _ = run(CANCEL, 3)
        self.no_stale(state, 1, 'before fresh request')
        result, observed = m.r2_apply_host(state, event(CANCEL, 4))
        self.assertEqual(observed, {'accepted': True, 'action': 'send_request'})
        self.assertEqual(result['pending'], [a.pending(d.SELFTEST_REQ, 3, 200)])
        self.assertEqual(result, expected(CANCEL, 4))

    def test_no_stale_teardown_at_old_deadline(self):
        state, _ = run(CANCEL, 4)
        self.no_stale(state, 1, 'at retry')
        for now in (5000, 5199):
            state, observed = m.r2_apply_host(state, {'kind': 'tick', 'now_ms': now})
            self.assertEqual(observed, {'accepted': False, 'action': 'no_expiry',
                                        'expired': []})
            self.assertEqual(state['phase'], 'SELFTEST_PENDING')
        self.assertEqual(state, expected(CANCEL, 6))
        # The NEW request still owns its own exact deadline (200 + 5000).
        result, observed = m.r2_apply_host(state, {'kind': 'tick', 'now_ms': 5200})
        self.assertEqual(observed, {'accepted': False,
                                    'action': 'request_timeout_teardown',
                                    'expired': ['SELFTEST_REQ']})
        self.assertEqual(result, teardown(expected(CANCEL, 6), 5200,
                                          rejected_TE_DEADLINE=1))

    def test_heartbeat_retained_after_cancellation(self):
        state, observed = run(HEARTBEAT, 4)
        self.no_stale(state, 1, 'with unrelated heartbeat')
        self.assertEqual(observed, {'accepted': True, 'action': 'selftest_cancelled'})
        self.assertEqual(state['pending'], [a.pending(d.HEARTBEAT, 2, 100)])
        self.assertEqual(state, expected(HEARTBEAT, 4))
        # The retained heartbeat keeps its own deadline: 100 + 1000.
        result, observed = m.r2_apply_host(state, {'kind': 'tick', 'now_ms': 1100})
        self.assertEqual(observed, {'accepted': False, 'action': 'heartbeat_timeout',
                                    'expired': ['HEARTBEAT']})
        want = dict(expected(HEARTBEAT, 4), now_ms=1100, pending=[],
                    missed_heartbeats=1)
        want['counters'] = a.counters(want, rejected_TE_DEADLINE=1, missed_heartbeat=1)
        self.assertEqual(result, want)

    def test_late_original_result_rejected_after_retry(self):
        state, _ = run(CANCEL, 4)
        self.no_stale(state, 1, 'before late original result')
        late = a.event_frame(d.SELFTEST_RESULT, PASS_PAYLOAD, now_ms=300,
                             seq=2, reply_to_seq=1)
        result, observed = m.r2_apply_host(state, late)
        self.assertEqual(observed, {'accepted': False, 'action': 'correlation_rejected'})
        retry = expected(CANCEL, 4)
        want = dict(retry, now_ms=300, last_rx_seq=2,
                    last_rx_logical_hex=late['logical_hex'],
                    counters=a.counters(retry, rejected_TE_SEQUENCE=1))
        self.assertEqual(result, want)
        self.assertIsNone(result['selftest_overall'])

    def test_aborted_just_before_original_deadline_retires_request(self):
        start = late_abort_start()
        reply = a.event_frame(d.ABORTED, d.pl_aborted(7, d.TO_ABORTED, d.DS_OK),
                              now_ms=4999, seq=1, reply_to_seq=2)
        result, observed = m.r2_apply_host(start, reply)
        self.no_stale(result, 1, 'at 4999 ms')
        self.assertEqual(observed, {'accepted': True, 'action': 'selftest_cancelled'})
        self.assertEqual(result, dict(start, now_ms=4999, phase='SESSION', pending=[],
                                      last_rx_seq=1,
                                      last_rx_logical_hex=reply['logical_hex'],
                                      counters=a.counters(start, accepted=1)))
        # Neither cancelled request can expire later.
        tick, observed = m.r2_apply_host(result, {'kind': 'tick', 'now_ms': 5000})
        self.assertEqual(observed, {'accepted': False, 'action': 'no_expiry', 'expired': []})
        self.assertEqual(tick['phase'], 'SESSION')

    def test_batch23_flows_complete_state(self):
        for flow in FLOWS.values():
            state = copy.deepcopy(flow['start'])
            for number, item in enumerate(flow['steps'], 1):
                state, observed = m.r2_apply_host(state, item['event'])
                if item['expect_observed'].get('action') == 'selftest_cancelled':
                    if any(p['type'] == d.SELFTEST_REQ for p in state['pending']):
                        self.fail(f"{STALE}: {flow['id']} step {number}")
                self.assertEqual(state, item['expect_state'], f"{flow['id']} step {number}")
                self.assertEqual(observed, item['expect_observed'],
                                 f"{flow['id']} step {number} observed")

    # --- controls: identical on old and corrected models ------------------
    def test_rejected_aborted_keeps_cancelled_request(self):
        before = expected(CANCEL, 2)
        good = d.pl_aborted(7, d.TO_ABORTED, d.DS_OK)
        cases = (('wrong_run', good, {'run_id': a.R}, 'run_identity_rejected',
                  'rejected_TE_IDENTITY'),
                 ('wrong_reason', d.pl_aborted(8, d.TO_ABORTED, d.DS_OK), {},
                  'abort_reason_rejected', 'rejected_TE_PAYLOAD'),
                 ('names_selftest_seq', good, {'reply_to_seq': 1},
                  'correlation_rejected', 'rejected_TE_SEQUENCE'),
                 ('unknown_seq', good, {'reply_to_seq': 9},
                  'correlation_rejected', 'rejected_TE_SEQUENCE'))
        for label, payload, over, action, counter in cases:
            with self.subTest(case=label):
                kw = dict(seq=1, reply_to_seq=2)
                kw.update(over)
                reply = a.event_frame(d.ABORTED, payload, now_ms=150, **kw)
                result, observed = m.r2_apply_host(before, reply)
                self.assertEqual(observed, {'accepted': False, 'action': action})
                self.assertEqual(result, dict(before, now_ms=150, last_rx_seq=1,
                                              last_rx_logical_hex=reply['logical_hex'],
                                              counters=a.counters(before, **{counter: 1})))
                self.assertEqual(len(stale(result, 1)), 1)

    def test_duplicate_and_stale_aborted_after_cancellation(self):
        cancelled = expected(CANCEL, 3)
        duplicate = event(CANCEL, 3)
        duplicate['now_ms'] = 160
        result, observed = m.r2_apply_host(cancelled, duplicate)
        self.assertEqual(observed, {'accepted': False, 'action': 'duplicate_reply_dropped'})
        self.assertEqual(result, dict(cancelled, now_ms=160,
                                      counters=a.counters(cancelled, duplicate=1)))
        payload = d.pl_aborted(7, d.TO_ABORTED, d.DS_OK)
        for start, now in ((cancelled, 170), (expected(CANCEL, 4), 250)):
            with self.subTest(phase=start['phase']):
                reply = a.event_frame(d.ABORTED, payload, now_ms=now, seq=2,
                                      reply_to_seq=2)
                result, observed = m.r2_apply_host(start, reply)
                self.assertEqual(observed, {'accepted': False,
                                            'action': 'correlation_rejected'})
                self.assertEqual(result, dict(start, now_ms=now, last_rx_seq=2,
                                              last_rx_logical_hex=reply['logical_hex'],
                                              counters=a.counters(start, rejected_TE_SEQUENCE=1)))

    def test_abort_deadline_equality_precedes_aborted(self):
        before = expected(CANCEL, 2)
        reply = a.event_frame(d.ABORTED, d.pl_aborted(7, d.TO_ABORTED, d.DS_OK),
                              now_ms=1100, seq=1, reply_to_seq=2)
        result, observed = m.r2_apply_host(before, reply)
        self.assertEqual(observed, {'accepted': False,
                                    'action': 'request_timeout_teardown',
                                    'expired': ['ABORT']})
        self.assertEqual(result, teardown(before, 1100, rejected_TE_DEADLINE=1))

    def test_original_selftest_deadline_equality_precedes_aborted(self):
        start = late_abort_start()
        reply = a.event_frame(d.ABORTED, d.pl_aborted(7, d.TO_ABORTED, d.DS_OK),
                              now_ms=5000, seq=1, reply_to_seq=2)
        result, observed = m.r2_apply_host(start, reply)
        self.assertEqual(observed, {'accepted': False,
                                    'action': 'request_timeout_teardown',
                                    'expired': ['SELFTEST_REQ']})
        self.assertEqual(result, teardown(start, 5000, rejected_TE_DEADLINE=1))

    def test_late_original_result_after_cancellation_rejected(self):
        cancelled = expected(CANCEL, 3)
        late = a.event_frame(d.SELFTEST_RESULT, PASS_PAYLOAD, now_ms=160,
                             seq=2, reply_to_seq=1)
        result, observed = m.r2_apply_host(cancelled, late)
        self.assertEqual(observed, {'accepted': False, 'action': 'correlation_rejected'})
        self.assertEqual(result, dict(cancelled, now_ms=160, last_rx_seq=2,
                                      last_rx_logical_hex=late['logical_hex'],
                                      counters=a.counters(cancelled, rejected_TE_SEQUENCE=1)))
        self.assertIsNone(result['selftest_overall'])

    def test_run_abort_semantics_unchanged(self):
        start = a.host(phase='RUNNING', now_ms=1200, tx_seq=51,
                       pending=[a.pending(d.HEARTBEAT, 13, 1000),
                                a.pending(d.ABORT, 50, 1000, target_run_id=a.R,
                                          reason_code=7)])
        reply = a.event_frame(d.ABORTED, d.pl_aborted(7, d.TO_ABORTED, d.DS_OK),
                              now_ms=1201, run_id=a.R, seq=60, reply_to_seq=50)
        result, observed = m.r2_apply_host(start, reply)
        self.assertEqual(observed, {'accepted': True, 'action': 'run_aborted'})
        self.assertEqual(result, dict(start, now_ms=1201, phase='TERMINATED',
                                      run_outcome='ABORTED', pending=[],
                                      last_rx_seq=60,
                                      last_rx_logical_hex=reply['logical_hex'],
                                      counters=a.counters(start, accepted=1)))


if __name__ == '__main__':
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(R2SelftestCleanupChecks)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if negative:
        def name(test):
            # A subTest failure is reported on a _SubTest wrapper; use its parent.
            return getattr(test, 'test_case', test)._testMethodName
        failures = {}
        for test, message in result.failures:
            failures.setdefault(name(test), []).append(message)
        failures = {key: '\n'.join(value) for key, value in failures.items()}
        errors = sorted({name(test) for test, _ in result.errors})
        specific = (result.testsRun > 0 and not result.skipped and not errors and
                    set(failures) == set(DEFECT) and
                    all(DEFECT[name] in message for name, message in failures.items()))
        print('NEGATIVE_CONTROL: model=' + model_label +
              f' tests_run={result.testsRun} failing={sorted(failures)} errors={errors}')
        print('NEGATIVE_CONTROL: SELFTEST_CLEANUP_DEFECT_REPRODUCED' if specific else
              'NEGATIVE_CONTROL: DEFECT_NOT_REPRODUCED')
        raise SystemExit(0 if specific else 1)
    raise SystemExit(0 if result.wasSuccessful() and result.testsRun > 0 else 1)
