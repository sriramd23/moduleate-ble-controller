"""Orchestrator adversarial checks, synthetic fixtures, not production tests."""
import unittest
import derive as d
import scenarios as s
import state_model as m

class ReviewChecks(unittest.TestCase):
    def test_sample_config_matches_channel_but_os_bit_can_change(self):
        payload=d.pl_sample(0,0,0,d.profile1_config_readback(0),1,2,3)
        self.assertIsNone(m._payload_check(d.SAMPLE,payload))
        bad=bytearray(payload);bad[4:6]=b'\0\0'
        self.assertIsNotNone(m._payload_check(d.SAMPLE,bytes(bad)))
        changed=bytearray(payload);changed[4]^=0x80
        self.assertIsNone(m._payload_check(d.SAMPLE,bytes(changed)))
    def test_aborted_run_cannot_revive(self):
        start=s.host_state(run_outcome='ABORTED',samples=[{'channel_index':c,'sample_index':0} for c in range(4)])
        got=m.apply_host(start,s.rx(d.RUN_COMPLETE,d.pl_run_complete(d.TO_COMPLETED,4,4,d.DS_OK,74000,0),run_id=s.R,reply_to_seq=4))
        self.assertEqual(got['run_outcome'],'ABORTED')

    def test_error_must_name_actual_request(self):
        start=s.host_state(pending=[s.pending(d.HEARTBEAT,13,9800)])
        got=m.apply_host(start,s.rx(d.ERROR,d.pl_error(d.TE_PAYLOAD,1,d.ABORT,99),run_id=s.R,reply_to_seq=13))
        self.assertFalse(got['accepted'])

    def test_zero_boot_cannot_bind(self):
        start=s.host_state(phase='CONNECTING',boot_id=0,run_id=0,pending=[s.pending(d.HELLO,1,9800)])
        payload=d.pl_hello_ack(1,d.NONCE_A,d.LABEL_A,d.CAP_SINGLE_SHOT,d.FW_BUILD_A,d.DRV_SRC_A,0,0,b'\0'*8,192,4)
        self.assertFalse(m.apply_host(start,s.rx(d.HELLO_ACK,payload,boot_id=0,reply_to_seq=1))['accepted'])

    def test_run_echo_requires_full_request_context(self):
        req=s.pending(d.RUN_START,4,9800);req['recipe_sha256']=d.RECIPE_A.hex()
        start=s.host_state(phase='RUN_PENDING',pending=[req])
        bad=s.rx(d.RUN_ACCEPTED,d.pl_run_accepted(b'\0'*8,4),run_id=s.R,reply_to_seq=4)
        good=s.rx(d.RUN_ACCEPTED,d.pl_run_accepted(d.RECIPE_A[:8],4),run_id=s.R,reply_to_seq=4)
        self.assertFalse(m.apply_host(start,bad)['accepted'])
        self.assertTrue(m.apply_host(start,good)['accepted'])

    def test_run_supervisor_does_not_invent_driver_error(self):
        start=s.device_state(run_state='RS_RUNNING',run_start_ms=0,last_owner_hb_ms=29000,
            active_run_id=s.R,admit_seq=4,first_driver_status=d.DS_OK)
        got=m.apply_device(start,{'kind':'tick','now_ms':30000})
        payload=bytes.fromhex(got['wire_response']['payload_hex'])
        self.assertEqual(payload[0],d.TO_FAILED)
        self.assertEqual(payload[3],d.DS_OK)

    def test_fresh_hello_can_replace_quiescent_session(self):
        start=s.device_state(last_rx_seq=400,tx_seq=65535)
        event=s.rx(d.HELLO,s.HELLO_PL,session_id=s.S_OTHER,boot_id=0,seq=1)
        got=m.apply_device(start,event)
        self.assertEqual(got['session_action'],'bind')
        self.assertEqual(got['tx_seq_after'],1)

    def test_invalid_epoch_blocks_bound_run(self):
        got=m.apply_device(s.device_state(epoch_valid=False,selftest_overall=d.ST_PASS),
                           s.rx(d.RUN_START,s.RUN_START_PL,run_id=s.R))
        self.assertFalse(got['accepted'])
        self.assertIsNone(got['wire_response'])

    def test_completed_with_driver_failure_is_not_complete(self):
        samples=[{'channel_index':c,'sample_index':0} for c in range(4)]
        got=m.apply_host(s.host_state(samples=samples),s.rx(d.RUN_COMPLETE,
            d.pl_run_complete(d.TO_COMPLETED,4,4,3,74000,0),run_id=s.R,reply_to_seq=4))
        self.assertNotEqual(got['run_outcome'],'COMPLETED')

    def test_selftest_abort_creates_no_run(self):
        start=s.host_state(phase='ABORTING',run_id=0,run_outcome=None,
                           pending=[s.pending(d.ABORT,5,9800)])
        got=m.apply_host(start,s.rx(d.ABORTED,d.pl_aborted(1,d.TO_ABORTED,d.DS_OK),reply_to_seq=5))
        self.assertEqual(got['next_phase'],'SESSION')
        self.assertIsNone(got['run_outcome'])

    def test_conversion_done_after_abort_does_not_emit_sample(self):
        got=m.apply_device(s.device_state(),dict(kind='conversion_done',now_ms=10000,
            t_start_us=10,t_ready_us=20,t_result_us=30,channel_index=0,raw_code=0))
        self.assertFalse(got['accepted'])
        self.assertIsNone(got['wire_response'])

    def test_selftest_done_at_expiry_is_not_pass(self):
        got=m.apply_device(s.device_state(run_state='RS_SELFTEST',work_active=True,
                selftest_start_ms=5000,selftest_req_seq=2),
            dict(kind='selftest_done',now_ms=10000,overall=d.ST_PASS,attempted=1,passed=1,detail_flags=0))
        self.assertNotEqual(got['session_action'],'record_selftest')

    def test_conversion_counter_wrap_does_not_bypass_deadline(self):
        got=m.apply_device(s.device_state(run_state='RS_RUNNING',active_run_id=s.R,
                admit_seq=4,run_start_ms=9000,last_owner_hb_ms=9500),
            dict(kind='conversion_done',now_ms=10000,t_start_us=0xfffffff0,
                 t_ready_us=1,t_result_us=30000,channel_index=0,raw_code=0))
        self.assertEqual(got['session_action'],'run_failed')

    def test_hello_payload_is_validated(self):
        self.assertIsNotNone(m._payload_check(d.HELLO,d.pl_hello(2,2,1)))
        self.assertIsNotNone(m._payload_check(d.HELLO,d.pl_hello(1,1,0)))

    def test_selftest_count_bounds(self):
        self.assertIsNotNone(m._payload_check(d.SELFTEST_RESULT,d.pl_selftest_result(d.ST_PASS,1,2,0)))

    def test_hello_ack_fields(self):
        payload=d.pl_hello_ack(1,d.NONCE_A,d.LABEL_A,d.CAP_SINGLE_SHOT,d.FW_BUILD_A,
            d.DRV_SRC_A,0,0,b'\0'*8,192,4)
        for offset,value in [(1,2),(53,1),(55,0),(45,1),(6,1)]:
            with self.subTest(offset=offset):
                bad=bytearray(payload);bad[offset]=value
                self.assertIsNotNone(m._payload_check(d.HELLO_ACK,bytes(bad)))

    def test_unknown_driver_and_lifecycle_values(self):
        self.assertIsNotNone(m._payload_check(d.RUN_COMPLETE,d.pl_run_complete(d.TO_COMPLETED,4,4,12,1,0)))
        self.assertIsNotNone(m._payload_check(d.HEARTBEAT_ACK,d.pl_heartbeat_ack(99,0)))

if __name__=='__main__': unittest.main(verbosity=2)
