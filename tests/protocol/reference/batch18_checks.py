#!/usr/bin/env python3
"""Independent D43 boundary assertions; synthetic reference evidence only."""
import copy
import importlib.util
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

import author_device_flows as a
import state_model as m

# Optional preserved model is a negative control, never promoted evidence.
if '--model' in sys.argv:
    i = sys.argv.index('--model')
    path = Path(sys.argv[i + 1]).resolve()
    del sys.argv[i:i + 2]
    spec = importlib.util.spec_from_file_location('boundary_model', path)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)


def running(**over):
    state = a.base(run_state='RS_RUNNING', work_active=True, operation='run',
                   operation_token='owned', now_ms=100, bound_session_id=a.S,
                   last_rx_seq=4, active_run_id=a.R, highest_run_id=a.R,
                   admit_seq=4, run_start_ms=100, last_owner_hb_ms=100,
                   selftest_overall=1, tx_seq=10, tx_generation=9,
                   counters={'accepted': 4})
    state.update(over)
    return state


def heartbeat(seq=5, now=110):
    return a.at(a.rx(a.HEARTBEAT, b'', run=a.R, seq=seq), now)


def conversion(now=110):
    return dict(kind='conversion_done', now_ms=now, operation_token='owned',
                session_id=a.S, boot_id=a.B, request_seq=4, channel_index=0,
                raw_code=100, config_readback=0xC383, driver_status=0,
                t_start_us=1000, t_ready_us=1040, t_result_us=1080)


def pending(seq=9, token=9):
    return a.tx('HEARTBEAT_ACK', 4, a.heartbeat_ack_payload(3, 0),
                'HEARTBEAT_ACK', 'RS_RUNNING', seq, 100, 100, 1000, token)


class D43Checks(unittest.TestCase):
    def assert_fault_owner(self, state):
        self.assertEqual(state['run_state'], 'RS_FAULT')
        self.assertEqual(state['bound_session_id'], a.S)
        self.assertEqual(state['cancellation']['operation_token'], 'owned')
        self.assertEqual(state['cancellation']['session_id'], a.S)
        self.assertTrue(state['work_active'])

    def test_legal_command_capacity_failure_has_no_commit(self):
        for boundary in ({'tx_seq': 65536}, {'tx_generation': 0xFFFFFFFF}):
            with self.subTest(boundary=boundary):
                start = running(**boundary)
                before = copy.deepcopy(start)
                state, result = m.r2_apply_device(start, heartbeat())
                self.assertEqual(start, before)
                self.assertFalse(result['accepted'])
                self.assert_fault_owner(state)
                self.assertEqual(state['last_rx_seq'], 5)
                self.assertEqual(state['counters'], {'accepted': 4, 'rejected_TE_RESOURCE': 1})
                for key in ('cache', 'last_owner_hb_ms', 'operation_token', 'tx_seq', 'tx_generation'):
                    self.assertEqual(state[key], start[key])

    def test_semantic_rejection_and_exhaustion_overrides_occupied_buffer(self):
        for boundary in ({'tx_seq': 65536}, {'tx_generation': 0xFFFFFFFF}):
            for resource in (False, True):
                with self.subTest(boundary=boundary, resource=resource):
                    start = running(tx_pending=pending(), **boundary)
                    event = a.rx(a.RUN_START, a.run_payload(), run=a.R2, seq=5, token='new') if resource else a.rx(a.SELFTEST_REQ, b'', seq=5, token='new')
                    state, result = m.r2_apply_device(start, a.at(event, 110))
                    self.assertFalse(result['accepted'])
                    self.assertEqual(result['local_class'], 'TE_RESOURCE')
                    self.assert_fault_owner(state)
                    self.assertEqual(state['last_rx_seq'], 5)
                    expected = {'accepted': 4, 'rejected_TE_RESOURCE': 1}
                    # Both commands hit NOT_QUIESCENT before resource semantics.
                    expected['rejected_TE_STATE'] = 1
                    self.assertEqual(state['counters'], expected)
                    self.assertEqual(state['tx_pending'], start['tx_pending'])
                    self.assertEqual(state['cache'], start['cache'])
                    # A matching completion only releases; it cannot revive the run.
                    released, outcome = m.r2_apply_device(state, dict(kind='tx_done',
                        now_ms=120, seq=9, token=9, session_id=a.S, boot_id=a.B, ok=True))
                    self.assertFalse(outcome['accepted'])
                    self.assertIsNone(released['tx_pending'])
                    self.assert_fault_owner(released)

    def test_ordinary_buffer_occupancy_does_not_invalidate(self):
        start = running(tx_pending=pending())
        state, result = m.r2_apply_device(start, heartbeat())
        self.assertFalse(result['accepted'])
        self.assertEqual(state['run_state'], 'RS_RUNNING')
        self.assertIsNone(state['cancellation'])
        self.assertEqual(state['last_owner_hb_ms'], 100)
        self.assertEqual(state['counters'], {'accepted': 4, 'rejected_TE_RESOURCE': 1})

    def test_cached_final_sequence_cannot_replay_while_owned(self):
        event = heartbeat(seq=4)
        wire = dict(type_name='HEARTBEAT_ACK', reply_to_seq=4,
                    payload_hex=a.heartbeat_ack_payload(3, 0), seq=65535)
        start = running(tx_seq=65536, tx_pending=pending(seq=65535),
                        cache={'request_logical_hex': event['logical_hex'], 'response': wire})
        state, result = m.r2_apply_device(start, event)
        self.assertFalse(result['accepted'])
        self.assert_fault_owner(state)
        self.assertEqual(state['tx_generation'], 9)
        self.assertEqual(state['tx_pending'], start['tx_pending'])
        self.assertEqual(state['counters'], {'accepted': 4, 'duplicate': 1, 'rejected_TE_RESOURCE': 1})

    def test_final_legal_error_sequence_is_reserved(self):
        state, result = m.r2_apply_device(running(tx_seq=65535),
            a.at(a.rx(a.SELFTEST_REQ, b'', seq=5, token='new'), 110))
        self.assertFalse(result['accepted'])
        self.assertEqual(result['local_class'], 'TE_STATE')
        self.assertEqual(state['tx_pending']['seq'], 65535)
        self.assertEqual(state['tx_seq'], 65536)
        self.assertEqual(state['counters'], {'accepted': 4, 'rejected_TE_STATE': 1})

    def test_failed_sample_reservation_never_appends(self):
        for boundary in ({'tx_seq': 65536}, {'tx_generation': 0xFFFFFFFF}):
            for occupied in (False, True):
                with self.subTest(boundary=boundary, occupied=occupied):
                    start = running(tx_pending=pending() if occupied else None, **boundary)
                    state, result = m.r2_apply_device(start, conversion())
                    self.assertFalse(result['accepted'])
                    self.assertEqual(state['samples'], [])
                    self.assert_fault_owner(state)
                    self.assertEqual(state['counters'], {'accepted': 4, 'rejected_TE_RESOURCE': 1})

    def test_last_generation_can_reserve_but_not_reset(self):
        state, result = m.r2_apply_device(running(tx_generation=0xFFFFFFFE), heartbeat())
        self.assertTrue(result['accepted'])
        self.assertEqual(state['tx_pending']['token'], 0xFFFFFFFF)
        failed, result = m.r2_apply_device(state, heartbeat(seq=6, now=120))
        self.assertFalse(result['accepted'])
        self.assert_fault_owner(failed)
        self.assertEqual(failed['counters'], {'accepted': 5, 'rejected_TE_RESOURCE': 1})
        quiet = a.base(run_state='RS_FAULT', bound_session_id=a.S, tx_generation=0xFFFFFFFF)
        refused, result = m.r2_apply_device(quiet,
            a.at(a.rx(a.HELLO, a.hello_payload(), session=a.S2, boot=0), 1))
        self.assertFalse(result['accepted'])
        self.assertEqual(refused['bound_session_id'], a.S)
        self.assertIsNone(refused['tx_pending'])

    def test_resource_counter_saturates_without_double_count(self):
        start = running(tx_seq=65536, counters={'accepted': 4, 'rejected_TE_RESOURCE': 0xFFFFFFFE})
        state, result = m.r2_apply_device(start,
            a.at(a.rx(a.RUN_START, a.run_payload(), run=a.R2, seq=5, token='new'), 110))
        self.assertFalse(result['accepted'])
        self.assertEqual(state['counters']['rejected_TE_RESOURCE'], 0xFFFFFFFF)
        self.assert_fault_owner(state)

    def test_injected_resource_rejection_counts_once(self):
        # Adapter unit test, not an end-to-end reachable command assertion:
        # RUN_ALREADY_ACTIVE is shadowed by NOT_QUIESCENT in current device_rx.
        # Freeze reservation counter behavior with an explicit semantic input.
        rejection = dict(accepted=False, session_action='none',
                         local_class='TE_RESOURCE',
                         counters={'rejected_TE_RESOURCE': 1},
                         wire_response=dict(type_name='ERROR', reply_to_seq=5,
                                            payload_hex='0a0205000005'))
        for occupied in (False, True):
            with self.subTest(occupied=occupied):
                start = running(tx_seq=65536, tx_pending=pending() if occupied else None)
                with patch.object(m, 'device_rx', return_value=rejection):
                    state, result = m.r2_apply_device(start, heartbeat())
                self.assertEqual(state['counters'], {'accepted': 4, 'rejected_TE_RESOURCE': 1})
                self.assertFalse(result['accepted'])
                self.assert_fault_owner(state)


if __name__ == '__main__':
    unittest.main(verbosity=2)
