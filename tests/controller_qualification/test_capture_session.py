"""T15 capture repair tests: fake serial + session extraction. Synthetic only,
never physical evidence. Run: python -m unittest (from this directory)."""
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools' / 'controller_qualification'))
import capture_mcu  # noqa: E402
import cq_session  # noqa: E402


class Clock:
    """Advances 1 ms per call; capture() calls it once per loop iteration."""
    def __init__(self, step=0.001):
        self.t, self.step = 0.0, step

    def __call__(self):
        self.t += self.step
        return self.t


class FakeSerial:
    """Scripted reads: bytes, b'' (timeout) or an exception instance."""
    def __init__(self, script):
        self.script = list(script)
        self.writes = 0

    def read(self, n):
        if not self.script:
            return b''
        item = self.script.pop(0)
        if isinstance(item, BaseException):
            raise item
        if isinstance(item, (bytes, bytearray)):
            assert len(item) <= n
        return item

    def write(self, *_):  # must never be called
        self.writes += 1
        raise AssertionError('capture must not write')


def qtx(fail=0):
    body = 'QTX1 ok=5 fail=%d part=0 rej=0 lost=0 ff=0 lf=0' % fail
    return '%s crc=%08x' % (body, zlib.crc32(body.encode()))


def stream(n_cnt=2, fail_at=None):
    lines = ['QT1 ls=1 k=BOOT v=1 c=00']
    ls = 2
    for i in range(n_cnt):
        lines.append('QT1 ls=%d k=RAW p=D c=00' % ls)
        ls += 1
        lines.append('t=%d AX=OK status line' % i)
        lines.append(qtx(1 if fail_at == i else 0))
        lines.append('QT1 ls=%d k=CNT t=%d c=00' % (ls, i))
        ls += 1
    return ('\n'.join(lines) + '\n').encode()


def chunks(b, size):
    return [b[i:i + size] for i in range(0, len(b), size)]


def run_capture(script, reads_before_stop=0, stop=lambda: False, **kw):
    """The duration expires after exactly reads_before_stop read() calls."""
    out = io.BytesIO()
    meta = capture_mcu.capture(FakeSerial(script), out,
                               duration_s=0.001 * reads_before_stop + 0.0005,
                               stop_requested=stop, clock=Clock(), **kw)
    meta['schema'] = 'CQCAP2'
    return out.getvalue(), meta


class FakeCq:
    def __init__(self):
        self.seen = None

    def analyze_mcu(self, lines):
        self.seen = lines
        return {'verdict': 'PASS'}


class CaptureTests(unittest.TestCase):
    def test_chunked_boundary_after_stop_preserves_all_bytes(self):
        pre = b'stale partial'  # joined to BOOT, like the observed failure
        data = pre + stream(3) + b'QT1 ls=99 k=RAW tail-after-boundary\n'
        for size in (1, 7, 64):
            raw, meta = run_capture(chunks(data, size), reads_before_stop=1)
            self.assertEqual(raw, data[:len(raw)])
            self.assertTrue(meta['complete'], meta)
            self.assertEqual(meta['raw_size'], len(raw))
            self.assertEqual(meta['raw_sha256'], hashlib.sha256(raw).hexdigest())
            end = meta['boundary_end_offset']
            self.assertTrue(raw[:end].endswith(b'k=CNT t=0 c=00\n'))
            self.assertEqual(meta['bytes_after_boundary'], len(raw) - end)
            self.assertNotIn(b'CQ_CAPTURE_END', raw)

    def test_cnt_before_stop_request_is_not_a_boundary(self):
        data = stream(2)
        first_cnt_end = data.index(b'k=CNT t=0 c=00\n') + 15
        script = [data[:first_cnt_end]] + [b''] * 3 + [data[first_cnt_end:]]
        raw, meta = run_capture(script, reads_before_stop=1)
        self.assertTrue(meta['complete'])
        self.assertGreater(meta['boundary_end_offset'], first_cnt_end)

    def test_truncated_cnt_at_end_is_incomplete_and_preserved(self):
        data = stream(1)[:-5]
        raw, meta = run_capture([data] + [b''] * 100, reads_before_stop=1)
        self.assertEqual(raw, data)
        self.assertFalse(meta['complete'])
        self.assertEqual(meta['errors'][0]['kind'], 'no_cnt_boundary_within_grace')

    def test_io_failure_mid_stream(self):
        data = stream(2)
        raw, meta = run_capture([data[:40], OSError('ClearCommError failed'), data[40:]],
                                reads_before_stop=10**6)
        self.assertEqual(raw, data[:40])
        self.assertFalse(meta['complete'])
        self.assertEqual(meta['errors'][0]['type'], 'OSError')
        self.assertEqual(meta['errors'][0]['offset'], 40)

    def test_interrupt_and_non_bytes(self):
        raw, meta = run_capture([b'abc', KeyboardInterrupt()], reads_before_stop=10**6)
        self.assertEqual((raw, meta['errors'][0]['kind']), (b'abc', 'interrupted'))
        raw, meta = run_capture([None], reads_before_stop=10**6)
        self.assertEqual(meta['errors'][0]['kind'], 'read_returned_non_bytes')

    def test_overlong_line_bounded(self):
        raw, meta = run_capture([b'x' * 100] * 5, reads_before_stop=10**6, max_pending=250)
        self.assertEqual(raw, b'x' * 300)
        self.assertEqual(meta['errors'][0]['kind'], 'line_exceeds_bound')
        self.assertLessEqual(meta['max_pending'], 350)

    def test_stop_file_triggers_stop(self):
        flag = {'n': 0}

        def stop():
            flag['n'] += 1
            return flag['n'] > 1
        data = stream(2)
        raw, meta = run_capture(chunks(data, 30), reads_before_stop=10**6, stop=stop)
        self.assertTrue(meta['complete'])
        self.assertEqual(meta['stop_request_reason'], 'stop_file')

    def test_finish_writes_exclusive_meta_and_detects_disk_mismatch(self):
        with tempfile.TemporaryDirectory() as d:
            raw_path, meta_path = Path(d, 'c.raw'), Path(d, 'c.raw.meta.json')
            with raw_path.open('xb') as f:
                meta = capture_mcu.capture(FakeSerial([stream(1)]), f, duration_s=0.0005,
                                           stop_requested=lambda: False, clock=Clock())
                meta['raw_sha256'] = '0' * 64  # simulate a lying in-memory hash
                capture_mcu.finish(raw_path, meta_path, meta, f)
            saved = json.loads(meta_path.read_text())
            self.assertFalse(saved['complete'])
            self.assertEqual(saved['errors'][-1]['kind'], 'raw_file_mismatch')
            with raw_path.open('ab') as f, self.assertRaises(FileExistsError):
                capture_mcu.finish(raw_path, meta_path, dict(meta), f)

    def test_await_reenumeration(self):
        class LP:
            def __init__(self, seq):
                self.seq = list(seq)

            def comports(self):
                n = self.seq.pop(0) if len(self.seq) > 1 else self.seq[0]
                return [type('P', (), {'serial_number': 'S', 'vid': 0x303A, 'pid': 0x1001,
                                       'device': 'COM9'})()] * n
        p = capture_mcu.await_reenumeration(LP([1, 1, 0, 0, 1]), 'S', 5, clock=Clock(0.01),
                                            sleep=lambda s: None)
        self.assertEqual(p.device, 'COM9')
        with self.assertRaises(RuntimeError):  # never vanished: nothing opened
            capture_mcu.await_reenumeration(LP([1]), 'S', 1, clock=Clock(0.01),
                                            sleep=lambda s: None)
        with self.assertRaises(RuntimeError):
            capture_mcu.await_reenumeration(LP([2]), 'S', 1, clock=Clock(0.01),
                                            sleep=lambda s: None)


class SessionTests(unittest.TestCase):
    def good(self, data=None, pre=b'stale partial'):
        data = pre + (data if data is not None else stream(2)) + b'after'
        return run_capture(chunks(data, 50))  # stop requested before the first read

    def verdict(self, raw, meta):
        return cq_session.analyze(raw, meta, cq=FakeCq())

    def test_good_session_declares_preamble_and_hands_only_qt1(self):
        raw, meta = self.good()
        fake = FakeCq()
        rep = cq_session.analyze(raw, meta, cq=fake)
        self.assertEqual(rep['verdict'], 'PASS', rep)
        self.assertEqual(rep['preamble']['bytes'], len(b'stale partial'))
        self.assertEqual(rep['boot_joined_preamble_bytes'], len(b'stale partial'))
        self.assertEqual(fake.seen[-1], cq_session.CQ_END)
        self.assertTrue(all(x.startswith('QT1 ') for x in fake.seen[:-1]))
        self.assertTrue(fake.seen[-2].startswith('QT1 ') and ' k=CNT ' in fake.seen[-2])

    def test_meta_tampering_and_capture_errors(self):
        raw, meta = self.good()
        for change in ({'raw_sha256': '0' * 64}, {'raw_size': 1}, {'complete': False},
                       {'errors': [{'kind': 'exception'}]}, {'boundary_end_offset': 5},
                       {'boundary_end_offset': None}, {'schema': 'CQCAP1'},
                       {'bytes_after_boundary': 0}):
            m = dict(meta, **change)
            self.assertEqual(self.verdict(raw, m)['verdict'], 'INVALID', change)
        self.assertEqual(self.verdict(raw + b'x', meta)['verdict'], 'INVALID')

    def mutate(self, old, new, count=1):
        data = stream(3).replace(old, new, count)
        raw, meta = self.good(data)
        return self.verdict(raw, meta)

    def test_interior_corruption_rejected(self):
        cases = [
            (b'QT1 ls=3 k=CNT', b'QT1 ls=4 k=CNT'),                     # lseq gap
            (b'status line\n', b'status lineQT1 ls=99 k=CNT x\n'),       # joined frame
            (b'status line\n', b'status line'),                          # status joined to QTX1
            (b'k=RAW p=D', b'k=RAW p=\x00'),                             # binary garbage
            (b'k=RAW p=D c=00\n', b'k=RAW p=D c=00\r\n'),                # CR inside frame
            (b'status line', b'rst:0x1 (POWERON)'),                      # reset in session
            (b'k=RAW p=D c=00\n', b'k=RAW p=D c=00\nQT1 ls=1 k=BOOT v=1 c=00\n'),  # 2nd boot
            (b'fail=0 part', b'fail=0 part'.replace(b'0', b'7')),        # QTX crc mismatch
        ]
        for old, new in cases:
            self.assertEqual(self.mutate(old, new)['verdict'], 'INVALID', (old, new))

    def test_transport_loss_rejected_even_after_recovery(self):
        raw, meta = self.good(stream(3, fail_at=0))
        rep = self.verdict(raw, meta)
        self.assertEqual(rep['verdict'], 'INVALID')
        self.assertTrue(any(r.startswith('transport_loss') for r in rep['reasons']))

    def test_missing_boot_or_qtx_or_short_session(self):
        data = stream(2)
        no_boot = data.replace(b'QT1 ls=1 k=BOOT v=1 c=00\n', b'')
        self.assertEqual(self.verdict(*self.good(no_boot))['verdict'], 'INVALID')
        no_qtx = b'\n'.join(x for x in data.split(b'\n') if not x.startswith(b'QTX1'))
        self.assertEqual(self.verdict(*self.good(no_qtx))['verdict'], 'INVALID')
        # Boundary inside the preamble before the BOOT frame.
        raw, meta = self.good(stream(1), pre=b'QT1 ls=7 k=CNT old\n')
        self.assertEqual(self.verdict(raw, meta)['verdict'], 'INVALID')


class RealAnalyzerTests(unittest.TestCase):
    """Uses the root cq/test_cq fixtures when present (absent from this snapshot)."""
    def test_scenario_through_session(self):
        try:
            import test_cq
        except ImportError:
            self.skipTest('cq/test_cq not in this snapshot')
        lines = test_cq.scenario(250).lines
        self.assertEqual(lines[-1], cq_session.CQ_END)
        # CQCAP2 firmware sends raw QT1 frames without the old ESP_LOG prefix.
        frames = [line[line.index('QT1 '):] for line in lines[:-1]]
        body = frames[:-1] + [qtx(), frames[-1]]
        head = b'junk' + ('\n'.join(body[:-1]) + '\n').encode()
        head_chunks = chunks(head, capture_mcu.READ_SIZE)
        raw, meta = run_capture(head_chunks + [(body[-1] + '\n').encode()],
                                reads_before_stop=len(head_chunks))
        self.assertTrue(meta['complete'], meta)
        rep = cq_session.analyze(raw, meta, cq=test_cq.cq)
        self.assertEqual(rep['mcu'], test_cq.cq.analyze_mcu(lines))


class RootBoundaryReviewTests(unittest.TestCase):
    """Additional fail-closed checks from integration review (synthetic)."""
    good = SessionTests.good
    verdict = SessionTests.verdict

    def test_reenumeration_waits_through_transient_reappearance(self):
        class Ports:
            def __init__(self):
                self.sequence = [1, 0, 1, 0, 1]
                self.calls = 0
            def comports(self):
                self.calls += 1
                count = self.sequence.pop(0) if self.sequence else 1
                return [type('Port', (), dict(serial_number='S', vid=0x303A,
                            pid=0x1001, device='COM9'))()] * count
        ports, clock = Ports(), Clock(0.01)
        result = capture_mcu.await_reenumeration(ports, 'S', 5, clock=clock,
                                                sleep=lambda _: None, stable_s=0.5)
        self.assertEqual(result.device, 'COM9')
        self.assertGreater(ports.calls, 20)
    def test_missing_error_metadata_is_unknown_not_clean(self):
        raw, meta = self.good()
        del meta['errors']
        self.assertEqual(self.verdict(raw, meta)['verdict'], 'INVALID')

    def test_unknown_marker_and_intervening_final_line(self):
        for extra in (b'QT2 ls=9 k=CNT\n', b'CQ_CAPTURE_END reason=complete\n'):
            raw, meta = self.good(stream(1).replace(b'status line\n', b'status line\n' + extra))
            self.assertEqual(self.verdict(raw, meta)['verdict'], 'INVALID')
        data = stream(1).replace(b'QT1 ls=3 k=CNT', b'intervening text\nQT1 ls=3 k=CNT')
        self.assertEqual(self.verdict(*self.good(data))['verdict'], 'INVALID')


if __name__ == '__main__':
    unittest.main()
