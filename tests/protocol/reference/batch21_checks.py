#!/usr/bin/env python3
"""D48 synthetic receive-gap checks, including a specific pre-D48 classifier."""
import importlib.util
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import author_device_flows as a
import derive as d
import state_model as m

negative = '--negative-control' in sys.argv
if negative:
    sys.argv.remove('--negative-control')
model_label = 'current'
if '--model' in sys.argv:
    index = sys.argv.index('--model')
    path = Path(sys.argv[index + 1]).resolve()
    model_label = str(path)
    del sys.argv[index:index + 2]
    try:
        spec = importlib.util.spec_from_file_location('d48_comparison_model', path)
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
    except Exception as exc:
        print(f'NEGATIVE_CONTROL: IMPORT_FAILED {type(exc).__name__}: {exc}')
        raise SystemExit(2)

DEFECT = {'test_generation_exhaustion_commits_gap',
          'test_sequence_exhaustion_commits_gap',
          'test_gap_saturates_at_uint32_max'}


def session(**over):
    state = a.base(run_state='RS_SESSION', now_ms=100,
                   bound_session_id=a.S, last_rx_seq=3, tx_seq=4,
                   tx_generation=3,
                   counters={'accepted': 3, 'sequence_gaps': 7})
    state.update(over)
    return state


class D48Checks(unittest.TestCase):
    def gap(self, state, event, expected):
        result, observed = m.r2_apply_device(state, event)
        self.assertEqual(result['counters'].get('sequence_gaps'), expected,
                         'D48_GAP_MISSING')
        return result, observed

    def test_generation_exhaustion_commits_gap(self):
        old_request = a.stats(3, 100)
        cache = {'request_logical_hex': old_request['logical_hex'],
                 'response': {'type_name': 'STATS_RESULT', 'reply_to_seq': 3,
                              'payload_hex': a.stats_payload({'accepted': 3}),
                              'seq': 3}}
        start = session(tx_generation=a.U32_MAX, cache=cache)
        result, observed = self.gap(start, a.stats(6, 100), 9)
        self.assertEqual(result['last_rx_seq'], 6)
        self.assertEqual(result['counters']['accepted'], 3)
        self.assertEqual(result['counters']['rejected_TE_RESOURCE'], 1)
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertIsNone(result['tx_pending'])
        self.assertEqual(result['cache'], cache)
        self.assertFalse(observed['accepted'])
        retry, retry_out = m.r2_apply_device(result, a.stats(6, 200))
        self.assertEqual(retry['counters']['sequence_gaps'], 9)
        self.assertEqual(retry['counters']['replay'], 1)
        self.assertEqual(retry_out['local_class'], 'TE_SEQUENCE')
        lower, lower_out = m.r2_apply_device(retry, a.stats(3, 300))
        self.assertEqual(lower['counters']['sequence_gaps'], 9)
        self.assertEqual(lower['counters']['replay'], 2)
        self.assertEqual(lower['cache'], cache)
        self.assertEqual(lower_out['local_class'], 'TE_SEQUENCE')

    def test_sequence_exhaustion_commits_gap(self):
        result, observed = self.gap(session(tx_seq=65536), a.stats(6, 100), 9)
        self.assertEqual(result['last_rx_seq'], 6)
        self.assertEqual(result['tx_seq'], 65536)
        self.assertEqual(result['tx_generation'], 3)
        self.assertEqual(result['counters']['rejected_TE_RESOURCE'], 1)
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertFalse(observed['accepted'])

    def test_semantic_error_reservation_commits_gap(self):
        bad = a.at(a.rx(a.STATS_REQ, b'\x01', seq=6), 100)
        result, observed = self.gap(session(tx_generation=a.U32_MAX), bad, 9)
        self.assertEqual(result['last_rx_seq'], 6)
        self.assertEqual(result['counters']['rejected_TE_PAYLOAD'], 1)
        self.assertEqual(result['counters']['rejected_TE_RESOURCE'], 1)
        self.assertEqual(result['counters']['accepted'], 3)
        self.assertEqual(result['run_state'], 'RS_FAULT')
        self.assertIsNone(result['tx_pending'])
        self.assertFalse(observed['accepted'])

    def test_gap_saturates_at_uint32_max(self):
        result, observed = self.gap(
            session(tx_generation=a.U32_MAX,
                    counters={'accepted': 3, 'sequence_gaps': a.U32_MAX - 1}),
            a.stats(6, 100), a.U32_MAX)
        self.assertEqual(result['counters']['rejected_TE_RESOURCE'], 1)
        self.assertFalse(observed['accepted'])

    def test_successful_reservation_counts_gap_once(self):
        result, observed = self.gap(session(), a.stats(6, 100), 9)
        self.assertTrue(observed['accepted'])
        self.assertEqual(result['counters']['accepted'], 4)
        self.assertEqual(result['tx_pending']['response']['payload_hex'],
                         a.stats_payload({'accepted': 4, 'sequence_gaps': 9}))

    def test_foreign_and_wrong_boot_do_not_count_gap(self):
        for event in (a.at(a.rx(a.STATS_REQ, b'', session=a.S2, seq=6), 100),
                      a.at(a.rx(a.STATS_REQ, b'', boot=a.B + 1, seq=6), 100)):
            with self.subTest(event=event['decoded']['session_id']):
                result, observed = m.r2_apply_device(session(), event)
                self.assertEqual(result['last_rx_seq'], 3)
                self.assertEqual(result['counters']['sequence_gaps'], 7)
                self.assertFalse(observed['accepted'])

    def test_wrong_direction_and_epoch_invalid_do_not_count_gap(self):
        logical = d.logical_frame(d.HELLO_ACK, b'', session_id=a.S,
                                  boot_id=a.B, run_id=0, seq=6)
        event = {'kind': 'rx_frame', 'now_ms': 100,
                 'logical_hex': logical.hex(), 'decoded': d.decode_fields(logical)}
        wrong, observed = m.r2_apply_device(session(), event)
        self.assertEqual(wrong['last_rx_seq'], 3)
        self.assertEqual(wrong['counters']['sequence_gaps'], 7)
        self.assertFalse(observed['accepted'])
        invalid, observed = m.r2_apply_device(session(epoch_valid=False), a.stats(6, 100))
        self.assertEqual(invalid['last_rx_seq'], 3)
        self.assertEqual(invalid['counters']['sequence_gaps'], 7)
        self.assertFalse(observed['accepted'])

    def test_occupied_tx_retains_owner_and_counts_semantic_gap(self):
        owner = a.tx('STATS_RESULT', 3, a.stats_payload({'accepted': 3}),
                     'STATS_RESULT', 'RS_SESSION', 3, 100, 100, 1000, 3)
        start = session(tx_pending=owner, work_active=True)
        result, observed = m.r2_apply_device(start, a.stats(6, 100))
        self.assertEqual(result['last_rx_seq'], 6)
        self.assertEqual(result['counters']['sequence_gaps'], 9)
        self.assertEqual(result['counters']['rejected_TE_STATE'], 1)
        self.assertEqual(result['counters']['rejected_TE_RESOURCE'], 1)
        self.assertEqual(result['tx_pending'], owner)
        self.assertEqual(result['run_state'], 'RS_SESSION')
        self.assertFalse(observed['accepted'])


if __name__ == '__main__':
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(D48Checks)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if negative:
        failures = {test._testMethodName: message for test, message in
                    result.failures + result.errors}
        specific = (result.testsRun > 0 and not result.skipped and
                    not result.errors and set(failures) == DEFECT and
                    all('D48_GAP_MISSING' in message for message in failures.values()))
        print('NEGATIVE_CONTROL: model=' + model_label +
              f' tests_run={result.testsRun} failing={sorted(failures)}')
        print('NEGATIVE_CONTROL: GAP_DEFECT_REPRODUCED' if specific else
              'NEGATIVE_CONTROL: DEFECT_NOT_REPRODUCED')
        raise SystemExit(0 if specific else 1)
    raise SystemExit(0 if result.wasSuccessful() and result.testsRun > 0 else 1)
