"""Root adversarial tests. Synthetic only, never physical evidence."""
import unittest
import test_cq as fixtures
from test_cq import cq, scenario, Trace, host_lines, mouse


class ReviewTests(unittest.TestCase):
    def test_complete_line_truncation_cannot_pass(self):
        lines = scenario(250).lines
        self.assertEqual(cq.analyze_mcu(lines[:-1])['verdict'], 'INCOMPLETE')
        self.assertEqual(cq.analyze_mcu(lines[:-2])['verdict'], 'INVALID')

    def test_malformed_crc_valid_payloads(self):
        for kind, fields in [
            ('CNT', dict(t=10, qhw=0, dd='oops', dps=0, bd=0, bps=0, bdrop=0)),
            ('TX', dict(p='B', t0=1, t1=2, it=1, gen=1, ep=1, ph=5, st=0, rc=0, r='00')),
            ('BATCH', dict(p='D', t=1, bs=1, ep=1, fl=0, n=2, e='1:0:1', q=1)),
            ('BATCH', dict(p='D', t=1, bs=1, ep=1, fl=0, n=1, e='1:0:9', q=1)),
        ]:
            tr = Trace().boot().rec(kind, **fields)
            self.assertEqual(cq.analyze_mcu(tr.lines)['verdict'], 'INVALID')

    def test_unknown_trace_schema_and_trailing_junk(self):
        lines = scenario(250).lines
        for changed in ([*lines[:-1], 'QT2 ls=1 k=BOOT', lines[-1]],
                        [lines[0] + ' garbage', *lines[1:]]):
            self.assertEqual(cq.analyze_mcu(changed)['verdict'], 'INVALID')

    def test_missing_producer_tail(self):
        tr = scenario(250, cnt_at_end=False)
        tr.ps['D'] += 1
        tr.cnt(10**9)
        tr.lines.append('CQ_CAPTURE_END reason=complete')
        self.assertEqual(cq.analyze_mcu(tr.lines)['verdict'], 'INVALID')

    def test_host_corruptions(self):
        good = host_lines([mouse(), fixtures.HostTests.END])
        cases = [
            [good[0], good[1].replace('qpc=2', 'qpc=0'), good[2]],
            [good[0], good[1] + ' bd=0', good[2]],
            [good[0], good[1], good[2].replace('errors=0', 'errors=1')],
            [good[0], good[1], good[2].replace('selected_present=1', 'selected_present=0')],
            host_lines(['k=REMOVAL', mouse(), 'k=ARRIVAL revalidated=0', fixtures.HostTests.END]),
        ]
        for lines in cases:
            self.assertEqual(cq.analyze_host(lines)['validity'], 'INVALID')


if __name__ == '__main__':
    unittest.main()
