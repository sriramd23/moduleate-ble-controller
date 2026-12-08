#!/usr/bin/env python3
"""Batch22/R1 synthetic checks: ordinary TX release cannot revive cancellation.

Usage:
    python batch22_checks.py
    python batch22_checks.py --model PATH [--negative-control]

With --negative-control the run succeeds (exit 0) only if exactly the named R1
defect tests fail, each with its named marker, and nothing errors or is skipped.
A model that cannot be loaded exits 2 and never counts as a reproduction.
"""
import copy
import importlib.util
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import author_device_flows as a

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
        spec = importlib.util.spec_from_file_location('r1_comparison_model', path)
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
    else:
        import state_model as m
    for name in ('r2_apply_device', 'r2_device_state', 'ModelError'):
        if not hasattr(m, name):
            raise ImportError(f'model lacks {name}')
except Exception as exc:
    print(f'NEGATIVE_CONTROL: IMPORT_FAILED {type(exc).__name__}: {exc}')
    raise SystemExit(2)

REVIVED = 'R1_TX_REVIVED'
INVARIANT = 'R1_INVARIANT_MISSING'
# Named R1 defect tests and the marker each must fail with on the old model.
DEFECT = {'test_driver_failure_overlap_release_keeps_cancellation': REVIVED,
          'test_host_loss_overlap_release_keeps_cancellation': REVIVED,
          'test_heartbeat_after_release_does_not_renew_liveness': REVIVED,
          'test_conversion_after_release_is_not_acquisition': REVIVED,
          'test_batch22_flows_complete_state': REVIVED,
          'test_invariant_rejects_executing_phase_with_cancellation': INVARIANT}

FLOWS = {flow['id']: flow for flow in a.batch22_flows()}
DRIVER = FLOWS['device/r1_driver_failure_while_run_accepted_tx_owned_keeps_cancellation']
HOSTLOSS = FLOWS['device/r1_host_loss_while_sample_tx_owned_keeps_cancellation']


def expected(flow, number):
    """Authored complete snapshot after 1-based step `number`."""
    return copy.deepcopy(flow['steps'][number - 1]['expect_state'])


def tx_done(state, now, ok=True, **over):
    tx = state['tx_pending']
    event = {'kind': 'tx_done', 'now_ms': now, 'seq': tx['seq'], 'token': tx['token'],
             'session_id': tx['session_id'], 'boot_id': tx['boot_id'], 'ok': ok}
    event.update(over)
    return event


class R1Checks(unittest.TestCase):
    def released(self, before, now):
        """Release the ordinary owned TX; the R1 marker is the first assertion."""
        result, observed = m.r2_apply_device(before, tx_done(before, now))
        self.assertEqual(result['run_state'], 'RS_ABORTING',
                         f"{REVIVED}: ordinary release produced {result['run_state']}")
        self.assertTrue(observed['accepted'])
        self.assertEqual(observed['action'], 'tx_released')
        self.assertIsNone(result['tx_pending'])
        self.assertEqual(result['cancellation'], before['cancellation'])
        self.assertEqual(result['operation'], 'run')
        self.assertEqual(result['operation_token'], before['operation_token'])
        self.assertTrue(result['work_active'])
        return result

    # --- named R1 defect tests -------------------------------------------
    def test_driver_failure_overlap_release_keeps_cancellation(self):
        before = expected(DRIVER, 2)
        self.assertEqual(before['tx_pending']['terminal'], 'RUN_ACCEPTED')
        result = self.released(before, 70020)
        self.assertEqual(result['first_driver_status'], 6)
        self.assertEqual(result['last_owner_hb_ms'], 70000)

    def test_host_loss_overlap_release_keeps_cancellation(self):
        before = expected(HOSTLOSS, 2)
        self.assertEqual(before['tx_pending']['terminal'], 'SAMPLE')
        result = self.released(before, 83010)
        self.assertEqual(result['expired_conditions'], ['HOST_LOSS'])
        self.assertEqual(len(result['samples']), 1)
        self.assertEqual(result['counters']['missed_heartbeat'], 1)

    def test_heartbeat_after_release_does_not_renew_liveness(self):
        for flow, now, seq, run_id in ((DRIVER, 70020, 22, a.R),
                                       (HOSTLOSS, 83010, 32, a.R2)):
            with self.subTest(flow=flow['id']):
                released = self.released(expected(flow, 2), now)
                hb = a.at(a.rx(a.HEARTBEAT, b'', run=run_id, seq=seq), now + 90)
                result, observed = m.r2_apply_device(released, hb)
                self.assertEqual(result['last_owner_hb_ms'], released['last_owner_hb_ms'])
                self.assertEqual(result['run_state'], 'RS_ABORTING')
                self.assertEqual(result['tx_pending']['response']['payload_hex'][:2], '05')
                self.assertEqual(result['tx_pending']['release_to'], 'RS_ABORTING')
                self.assertEqual(observed['action'], 'none')

    def test_conversion_after_release_is_not_acquisition(self):
        released = self.released(expected(HOSTLOSS, 2), 83010)
        event = {'kind': 'conversion_done', 'now_ms': 83020, 'operation_token': 'run-R1H',
                 'session_id': a.S, 'boot_id': a.B, 'request_seq': 31,
                 'channel_index': 1, 'raw_code': 101,
                 'config_readback': a.sample_config(1), 'driver_status': 0,
                 't_start_us': 2000, 't_ready_us': 2040, 't_result_us': 2080}
        result, observed = m.r2_apply_device(released, event)
        self.assertFalse(observed['accepted'])
        self.assertEqual(observed['action'], 'late_or_wrong_conversion')
        self.assertEqual(result['samples'], released['samples'])
        self.assertIsNone(result['tx_pending'])
        self.assertEqual(result['tx_seq'], released['tx_seq'])

    def test_batch22_flows_complete_state(self):
        for flow in FLOWS.values():
            state = copy.deepcopy(flow['start'])
            for number, item in enumerate(flow['steps'], 1):
                state, observed = m.r2_apply_device(state, item['event'])
                want = item['expect_state']
                if (want['run_state'] == 'RS_ABORTING' and state['run_state'] == 'RS_RUNNING'
                        and state['cancellation'] is not None):
                    self.fail(f"{REVIVED}: {flow['id']} step {number}")
                self.assertEqual(state, want, f"{flow['id']} step {number}")
                for key, value in item['expect_observed'].items():
                    self.assertEqual(observed.get(key), value,
                                     f"{flow['id']} step {number} observed {key}")

    def test_invariant_rejects_executing_phase_with_cancellation(self):
        cancelled = expected(DRIVER, 2)
        for phase in ('RS_RUNNING', 'RS_SELFTEST'):
            with self.subTest(phase=phase):
                bad = dict(cancelled, run_state=phase)
                if phase == 'RS_SELFTEST':
                    bad['cancellation'] = dict(bad['cancellation'], target='selftest')
                    bad['operation'] = 'selftest'
                with self.assertRaisesRegex(m.ModelError, 'cannot coexist with cancellation',
                                            msg=INVARIANT):
                    m.r2_device_state(bad)

    # --- controls: identical on old and corrected models ------------------
    def test_ordinary_release_without_cancellation_stays_running(self):
        admitted = expected(DRIVER, 1)
        result, observed = m.r2_apply_device(admitted, tx_done(admitted, 70005))
        self.assertTrue(observed['accepted'])
        self.assertEqual(result['run_state'], 'RS_RUNNING')
        self.assertIsNone(result['cancellation'])
        self.assertEqual(result['operation'], 'run')
        self.assertEqual(result['active_run_id'], a.R)
        self.assertTrue(result['work_active'])

    def test_terminal_releases_keep_release_targets(self):
        for flow, number, now, phase in ((DRIVER, 7, 71009, 'RS_READY'),
                                         (HOSTLOSS, 7, 83999, 'RS_FAULT')):
            with self.subTest(flow=flow['id']):
                prepared = expected(flow, number)
                result, observed = m.r2_apply_device(prepared, tx_done(prepared, now))
                self.assertTrue(observed['accepted'])
                self.assertEqual(result['run_state'], phase)
                self.assertEqual((result['active_run_id'], result['admit_seq'],
                                  result['samples'], result['work_active']),
                                 (0, 0, [], False))
        selftest = a.base(run_state='RS_COMPLETING', work_active=True, now_ms=20,
                          bound_session_id=a.S, last_rx_seq=2, tx_seq=3, tx_generation=2,
                          selftest_overall=1, selftest_req_seq=2, selftest_start_ms=10,
                          tx_pending=a.tx('SELFTEST_RESULT', 2, a.selftest_payload(),
                                          'SELFTEST_RESULT', 'RS_READY', 2, 20, 10, 5000, 2))
        result, observed = m.r2_apply_device(selftest, tx_done(selftest, 21))
        self.assertEqual(result['run_state'], 'RS_READY')
        self.assertEqual((result['selftest_req_seq'], result['selftest_start_ms']), (0, None))
        self.assertFalse(result['work_active'])

    def test_wrong_owner_release_retains_everything(self):
        before = expected(DRIVER, 2)
        for field, value in (('token', 39), ('seq', 39), ('session_id', a.S2),
                             ('boot_id', a.B + 1)):
            with self.subTest(field=field):
                result, observed = m.r2_apply_device(before, tx_done(before, 70020, **{field: value}))
                self.assertFalse(observed['accepted'])
                self.assertEqual(observed['action'], 'late_or_wrong_tx')
                self.assertEqual(result, dict(before, now_ms=70020))

    def test_failed_tx_during_cancellation_faults_and_keeps_owner(self):
        before = expected(HOSTLOSS, 2)
        result, observed = m.r2_apply_device(before, tx_done(before, 83010, ok=False))
        self.assertFalse(observed['accepted'])
        self.assertEqual(observed['action'], 'tx_failed')
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertEqual(result['cancellation'], before['cancellation'])
        self.assertEqual(result['operation'], 'run')
        self.assertIsNone(result['tx_pending'])
        self.assertTrue(result['work_active'])

    def test_deadline_equality_precedes_release(self):
        # Cancellation budget reached exactly (trigger 83000 + 1000).
        before = expected(HOSTLOSS, 2)
        result, observed = m.r2_apply_device(before, tx_done(before, 84000))
        self.assertFalse(observed['accepted'])
        self.assertEqual(observed['action'], 'expired_tx_released')
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertTrue(result['cancellation']['expired'])
        self.assertEqual(result['expired_conditions'], ['HOST_LOSS', 'ABORT_DEADLINE'])
        # RUN_ACCEPTED TX budget reached exactly (70000 + 1000) before 71010.
        before = expected(DRIVER, 2)
        result, observed = m.r2_apply_device(before, tx_done(before, 71000))
        self.assertFalse(observed['accepted'])
        self.assertEqual(observed['action'], 'expired_tx_released')
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertEqual(result['expired_conditions'], ['TX_DEADLINE'])
        self.assertFalse(result['cancellation']['expired'])
        self.assertIsNone(result['tx_pending'])

    def test_final_sequence_release_faults(self):
        before = expected(DRIVER, 2)
        before['tx_pending'] = dict(before['tx_pending'], seq=65535)
        before['tx_seq'] = 65536
        result, _ = m.r2_apply_device(before, tx_done(before, 70020))
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertEqual(result['cancellation'], before['cancellation'])
        self.assertIsNone(result['tx_pending'])

    def test_fault_release_stays_fault(self):
        before = dict(expected(HOSTLOSS, 2), run_state='RS_FAULT')
        result, observed = m.r2_apply_device(before, tx_done(before, 83010))
        self.assertFalse(observed['accepted'])
        self.assertEqual(observed['action'], 'expired_tx_released')
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertEqual(result['cancellation'], before['cancellation'])


if __name__ == '__main__':
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(R1Checks)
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
        print('NEGATIVE_CONTROL: R1_DEFECT_REPRODUCED' if specific else
              'NEGATIVE_CONTROL: DEFECT_NOT_REPRODUCED')
        raise SystemExit(0 if specific else 1)
    raise SystemExit(0 if result.wasSuccessful() and result.testsRun > 0 else 1)
