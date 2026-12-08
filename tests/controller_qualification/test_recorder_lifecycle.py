"""Task 3.2 recorder-lifetime tests: heartbeat, termination, flag stop, status
classification (incl. PID-reuse guard) and unchanged CQCAP2 output.

Synthetic/software only, never physical evidence. No serial port is opened:
pyserial is replaced by an in-memory fake. The launcher tests start only the
dummy stand-in recorder (a short-lived Python child), never a real recorder.
"""
import contextlib
import importlib.util
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import types
import unittest

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / 'tools' / 'controller_qualification'
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import capture_mcu  # noqa: E402
import cq_lifecycle as lc  # noqa: E402
import cq_session  # noqa: E402
from test_capture_session import Clock, FakeCq, FakeSerial, chunks, stream  # noqa: E402

ORIGINAL = (ROOT / 'docs' / 'archive' / 'fable-recorder-fix-2026-11' / 'tools'
            / 'controller_qualification' / 'capture_mcu.py')
VOLATILE_META = ('started_utc', 'ended_utc', 'elapsed_s')
WINDOWS = os.name == 'nt'


def load_original():
    """capture_mcu.py exactly as before task 3.2 (backup copy), or None."""
    if not ORIGINAL.is_file():
        return None
    spec = importlib.util.spec_from_file_location('capture_mcu_before_3_2', str(ORIGINAL))
    mod = importlib.util.module_from_spec(spec)
    saved, sys.dont_write_bytecode = sys.dont_write_bytecode, True  # keep the backup untouched
    try:
        spec.loader.exec_module(mod)
    finally:
        sys.dont_write_bytecode = saved
    return mod


def tempdir():
    return tempfile.TemporaryDirectory(ignore_cleanup_errors=True)


# --- fake pyserial for main() ---------------------------------------------------

DATA = b'stale partial' + stream(3) + b'QT1 ls=99 k=RAW after-boundary\n'
SPLIT = DATA.index(b'k=CNT t=1 c=00\n') + len(b'k=CNT t=1 c=00\n')
PRE, POST = chunks(DATA[:SPLIT], 50), [DATA[SPLIT:]]


class PortInfo:
    serial_number, vid, pid, device = 'SN-TEST', 0x303A, 0x1001, 'COMFAKE'


@contextlib.contextmanager
def fake_pyserial(flag_path, pre=PRE, post=POST, on_read=None):
    """Delivers `pre`; while returning its last chunk the operator 'creates' the
    stop flag; then `post` (holding the boundary CNT); then timeouts (b'')."""
    class Serial:
        def __init__(self, port=None, baudrate=None, timeout=None):
            self.port, self.dtr, self.rts = port, None, None
            self.script = list(pre) + list(post)
            self.reads = 0

        def open(self):
            assert self.dtr is False and self.rts is False

        def read(self, n):
            self.reads += 1
            if on_read is not None:
                on_read(self.reads)
            if self.reads == len(pre):
                Path(flag_path).touch()
            if not self.script:
                time.sleep(0.005)
                return b''
            return self.script.pop(0)

        def write(self, *_):
            raise AssertionError('capture must not write')

        def close(self):
            pass

    serial_mod = types.ModuleType('serial')
    tools_mod = types.ModuleType('serial.tools')
    lp_mod = types.ModuleType('serial.tools.list_ports')
    lp_mod.comports = lambda: [PortInfo()]
    serial_mod.Serial, serial_mod.tools, tools_mod.list_ports = Serial, tools_mod, lp_mod
    names = ('serial', 'serial.tools', 'serial.tools.list_ports')
    saved = {k: sys.modules.get(k) for k in names}
    sys.modules.update(zip(names, (serial_mod, tools_mod, lp_mod)))
    try:
        yield
    finally:
        for k, v in saved.items():
            if v is None:
                sys.modules.pop(k, None)
            else:
                sys.modules[k] = v


def run_main(mod, d, heartbeat=False, **fake_kw):
    d = Path(d)
    d.mkdir()
    out, flag, hb = d / 'c.raw', d / 'c.flag', d / 'c.hb.json'
    argv = ['--serial', 'SN-TEST', '--out', str(out), '--stop-file', str(flag),
            '--duration-s', '60']
    if heartbeat:
        argv += ['--heartbeat-file', str(hb)]
    with fake_pyserial(flag, **fake_kw), contextlib.redirect_stdout(io.StringIO()):
        code = mod.main(argv)
    meta = json.loads(Path(str(out) + '.meta.json').read_text(encoding='utf-8'))
    hbdoc = json.loads(hb.read_text(encoding='utf-8')) if heartbeat else None
    return code, out.read_bytes(), meta, hbdoc, sorted(p.name for p in d.iterdir())


def stable(meta):
    return {k: v for k, v in meta.items() if k not in VOLATILE_META}


# --- tests ----------------------------------------------------------------------

class OutputIdentityTests(unittest.TestCase):
    """An existing-style invocation still yields identical CQCAP2 raw+metadata."""

    def test_main_old_vs_new_identical_output(self):
        original = load_original()
        with tempdir() as d:
            new_code, new_raw, new_meta, _, new_files = run_main(capture_mcu, Path(d, 'new'))
            hb_code, hb_raw, hb_meta, hb, hb_files = run_main(capture_mcu, Path(d, 'hb'),
                                                                 heartbeat=True)
            self.assertEqual((new_code, hb_code), (0, 0))
            self.assertTrue(new_meta['complete'], new_meta)
            self.assertEqual(new_raw, DATA)
            self.assertEqual(new_meta['stop_request_offset'], SPLIT)
            self.assertEqual(new_meta['stop_request_reason'], 'stop_file')
            # A heartbeat run changes nothing in the evidence pair.
            self.assertEqual(hb_raw, new_raw)
            self.assertEqual(stable(hb_meta), stable(new_meta))
            self.assertEqual(new_files, ['c.flag', 'c.raw', 'c.raw.meta.json'])
            self.assertEqual(hb_files, ['c.flag', 'c.hb.json', 'c.raw', 'c.raw.meta.json'])
            self.assertNotIn('heartbeat', json.dumps(hb_meta))
            self.assertEqual(cq_session.analyze(new_raw, new_meta, cq=FakeCq())['verdict'], 'PASS')
            if original is None:
                self.skipTest('pre-change capture_mcu.py backup not present')
            old_code, old_raw, old_meta, _, old_files = run_main(original, Path(d, 'old'))
            self.assertEqual(old_code, new_code)
            self.assertEqual(old_raw, new_raw)
            self.assertEqual(stable(old_meta), stable(new_meta))
            self.assertEqual(sorted(old_meta), sorted(new_meta))
            self.assertEqual(old_files, new_files)

    def test_capture_function_old_vs_new_on_existing_fixtures(self):
        original = load_original()
        if original is None:
            self.skipTest('pre-change capture_mcu.py backup not present')
        data = b'stale partial' + stream(3) + b'QT1 ls=99 k=RAW tail\n'
        scripts = [(chunks(data, 7), 1), (chunks(data, 64), 1), ([stream(1)[:-5]] + [b''] * 50, 1),
                   ([data[:40], OSError('ClearCommError failed'), data[40:]], 10 ** 6),
                   ([b'abc', KeyboardInterrupt()], 10 ** 6), ([None], 10 ** 6),
                   ([b'x' * 100] * 5, 10 ** 6)]
        for script, reads in scripts:
            results = []
            for fn, kw in ((original.capture, {}), (capture_mcu.capture, {}),
                           (capture_mcu.capture, {'on_progress': lambda o, m: None,
                                                  'terminate_requested': lambda: None})):
                out = io.BytesIO()
                meta = fn(FakeSerial(list(script)), out, duration_s=0.001 * reads + 0.0005,
                          stop_requested=lambda: False, clock=Clock(), max_pending=250, **kw)
                results.append((out.getvalue(), meta))
            self.assertEqual(results[0], results[1], script[:1])
            self.assertEqual(results[0], results[2], script[:1])


class HeartbeatTests(unittest.TestCase):
    def test_rate_limited_atomic_monotonic(self):
        clock = Clock(0.25)
        with tempdir() as d:
            path = Path(d, 'r.hb.json')
            hb = lc.Heartbeat(path, 'test', interval_s=1.0, clock=clock, wall=lambda: 1.5e9, pid=42)
            written = [hb.beat('CAPTURING', bytes=i) for i in range(12)]
            self.assertEqual(written.count(True), 3)  # 12 x 0.25 s at a 1 s interval
            doc = json.loads(path.read_text())
            self.assertEqual((doc['schema'], doc['pid'], doc['state'], doc['seq']),
                             ('CQHB1', 42, 'CAPTURING', 3))
            self.assertEqual(doc['utc_epoch_ms'], 1500000000000)
            self.assertTrue(doc['utc'].endswith('Z'))
            self.assertIn('not capture evidence', doc['note'])
            self.assertFalse(Path(str(path) + '.tmp').exists())
            self.assertTrue(hb.beat('STOPPING', force=True))
            self.assertTrue(hb.final('COMPLETED', 0, capture_complete=True))
            doc = json.loads(path.read_text())
            self.assertEqual((doc['state'], doc['exit_status'], doc['seq']), ('COMPLETED', 0, 5))
            self.assertFalse(hb.beat('CAPTURING', force=True))  # nothing after the final state
            with self.assertRaises(ValueError):
                lc.Heartbeat(path, 't').final('CAPTURING', 0)

    def test_write_failure_is_counted_never_raised(self):
        with tempdir() as d:
            target = Path(d, 'is_a_dir')
            target.mkdir()
            hb = lc.Heartbeat(target, 'test')
            self.assertFalse(hb.beat('CAPTURING'))
            self.assertEqual(hb.failures, 1)
            delays = []
            self.assertFalse(hb.final('COMPLETED', 0, attempts=3, sleep=delays.append))
            self.assertEqual((hb.failures, len(delays)), (4, 2))
            self.assertTrue(hb.last_error)

    def test_capture_progress_hook_states_and_termination(self):
        data = stream(3)
        seen = []
        stop = {'n': 0}

        def stop_requested():
            stop['n'] += 1
            return stop['n'] > 3
        out = io.BytesIO()
        meta = capture_mcu.capture(FakeSerial(chunks(data, 30)), out, duration_s=10 ** 6,
                                   stop_requested=stop_requested, clock=Clock(),
                                   on_progress=lambda o, m: seen.append(
                                       (o, m['stop_request_reason'])))
        self.assertTrue(meta['complete'])
        self.assertEqual([r for _, r in seen[:3]], [None] * 3)
        self.assertEqual({r for _, r in seen[3:]}, {'stop_file'})
        self.assertEqual([o for o, _ in seen], sorted(o for o, _ in seen))
        # Polite termination: prompt stop, error recorded, bytes preserved, incomplete.
        calls = {'n': 0}

        def term():
            calls['n'] += 1
            return 'SIGBREAK' if calls['n'] > 2 else None
        out = io.BytesIO()
        meta = capture_mcu.capture(FakeSerial(chunks(data, 30)), out, duration_s=10 ** 6,
                                   stop_requested=lambda: False, clock=Clock(),
                                   terminate_requested=term)
        self.assertEqual(out.getvalue(), data[:60])
        self.assertFalse(meta['complete'])
        self.assertEqual(meta['errors'], [{'kind': 'terminated', 'signal': 'SIGBREAK',
                                           'offset': 60}])

    def test_main_heartbeat_final_after_metadata(self):
        with tempdir() as d:
            code, raw, meta, hb, _ = run_main(capture_mcu, Path(d, 'r'), heartbeat=True)
            self.assertEqual(code, 0)
            self.assertEqual((hb['state'], hb['exit_status'], hb['capture_complete']),
                             ('COMPLETED', 0, True))
            self.assertEqual((hb['raw_size'], hb['meta_file'], hb['recorder']),
                             (len(raw), 'c.raw.meta.json', 'capture_mcu'))
            self.assertIsNone(hb['termination'])
            self.assertGreaterEqual(hb['seq'], 4)  # STARTING, OPENING, CAPTURING.., FINALIZING, final

    def test_main_polite_termination_still_writes_metadata(self):
        if not hasattr(signal, 'raise_signal'):
            self.skipTest('signal.raise_signal unavailable')
        prev = signal.getsignal(signal.SIGTERM)

        def on_read(n):
            if n == 2:
                signal.raise_signal(signal.SIGTERM)
        with tempdir() as d:
            code, raw, meta, hb, _ = run_main(capture_mcu, Path(d, 't'), heartbeat=True,
                                              pre=PRE + [b''] * 5, on_read=on_read)
        self.assertEqual(code, 2)
        self.assertFalse(meta['complete'])
        self.assertEqual(meta['errors'][-1]['kind'], 'terminated')
        self.assertEqual(meta['errors'][-1]['signal'], 'SIGTERM')
        self.assertEqual(meta['raw_size'], len(raw))
        self.assertEqual((hb['state'], hb['exit_status'], hb['termination']),
                         ('COMPLETED', 2, 'SIGTERM'))
        self.assertEqual(signal.getsignal(signal.SIGTERM), prev)  # handler restored

    def test_main_rejects_existing_heartbeat_and_help_needs_no_pyserial(self):
        with tempdir() as d:
            hb = Path(d, 'x.hb.json')
            hb.write_text('{}')
            argv = ['--serial', 'S', '--out', str(Path(d, 'x.raw')), '--stop-file',
                    str(Path(d, 'x.flag')), '--duration-s', '5', '--heartbeat-file', str(hb)]
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as cm:
                capture_mcu.main(argv)
            self.assertEqual(cm.exception.code, 2)
            self.assertFalse(Path(d, 'x.raw').exists())
        saved = sys.modules.get('serial')
        sys.modules['serial'] = None  # any 'import serial' now fails
        try:
            with contextlib.redirect_stdout(io.StringIO()) as buf, \
                    self.assertRaises(SystemExit) as cm:
                capture_mcu.main(['--help'])
            self.assertEqual(cm.exception.code, 0)
            self.assertIn('--heartbeat-file', buf.getvalue())
        finally:
            if saved is None:
                sys.modules.pop('serial', None)
            else:
                sys.modules['serial'] = saved


class TerminationTests(unittest.TestCase):
    def test_console_events(self):
        t = lc.Termination(close_wait_s=0.05)
        self.assertFalse(t.console_event(0))  # CTRL_C: Python's KeyboardInterrupt path
        self.assertFalse(t.console_event(1))  # CTRL_BREAK: delivered as SIGBREAK
        self.assertIsNone(t())
        start = time.monotonic()
        self.assertTrue(t.console_event(2))   # CTRL_CLOSE: bounded wait, then handled
        self.assertGreaterEqual(time.monotonic() - start, 0.04)
        self.assertEqual(t(), 'CTRL_CLOSE_EVENT')
        t.done()
        t2 = lc.Termination(close_wait_s=30)
        t2.done()
        start = time.monotonic()
        self.assertTrue(t2.console_event(6))
        self.assertLess(time.monotonic() - start, 5)
        t2.request('SIGTERM')  # first reason wins
        self.assertEqual(t2(), 'CTRL_SHUTDOWN_EVENT')

    def test_signal_install_uninstall(self):
        if not hasattr(signal, 'raise_signal'):
            self.skipTest('signal.raise_signal unavailable')
        prev = signal.getsignal(signal.SIGTERM)
        t = lc.Termination().install()
        try:
            signal.raise_signal(signal.SIGTERM)
            self.assertEqual(t(), 'SIGTERM')
            if WINDOWS:
                self.assertTrue(t.console_handler_installed)
        finally:
            t.uninstall()
        self.assertEqual(signal.getsignal(signal.SIGTERM), prev)
        self.assertFalse(t.console_handler_installed)


REC = {'pid': 100, 'creation_filetime': 1234}
NOW = 1_800_000_000_000


def hbeat(state='CAPTURING', age_s=0.5, pid=100, **kw):
    d = {'schema': 'CQHB1', 'pid': pid, 'seq': 7, 'state': state,
         'utc_epoch_ms': NOW - int(age_s * 1000), 'exit_status': None}
    d.update(kw)
    return d


ALIVE = {'state': 'alive', 'creation_filetime': 1234, 'exit_code': None}
REUSED = {'state': 'alive', 'creation_filetime': 9999, 'exit_code': None}
EXITED = {'state': 'exited', 'creation_filetime': 1234, 'exit_code': 4294967295}
ABSENT = {'state': 'absent', 'creation_filetime': None, 'exit_code': None}


class ClassifyTests(unittest.TestCase):
    def status(self, proc, hb, completion=None, **kw):
        return lc.classify(REC, proc, hb, NOW, completion, **kw)

    def test_table(self):
        cases = [
            (ALIVE, hbeat(), None, 'RUNNING'),
            (ALIVE, hbeat(age_s=4.9), None, 'RUNNING'),
            (ALIVE, hbeat(age_s=5.1), None, 'STALLED'),
            (ALIVE, None, None, 'STALLED'),                        # no heartbeat yet/at all
            (ALIVE, hbeat(state='FINALIZING', age_s=30), None, 'RUNNING'),
            (ALIVE, hbeat(state='FINALIZING', age_s=61), None, 'STALLED'),
            (ALIVE, hbeat(age_s=-60), None, 'STALLED'),            # clock jumped
            (ABSENT, hbeat(), False, 'VANISHED'),                  # fresh beat, process gone
            (EXITED, hbeat(age_s=100), False, 'VANISHED'),         # killed: exit code kept
            (REUSED, hbeat(), False, 'VANISHED'),                  # PID reuse guard
            (REUSED, None, False, 'VANISHED'),
            (ABSENT, hbeat('COMPLETED', 9, exit_status=0), True, 'COMPLETED'),
            (ALIVE, hbeat('COMPLETED', 0, exit_status=2), True, 'COMPLETED'),  # exiting
            (REUSED, hbeat('COMPLETED', 99, exit_status=0), True, 'COMPLETED'),
            (ABSENT, hbeat('COMPLETED', 1, exit_status=0), False, 'UNKNOWN'),  # contradiction
            (ABSENT, hbeat('EXITED', 1, exit_status=3), None, 'EXITED'),
            ({'state': 'unknown'}, hbeat(), None, 'UNKNOWN'),
            (None, None, None, 'UNKNOWN'),
            (ALIVE, hbeat(pid=101), None, 'STALLED'),              # someone else's heartbeat
            (ABSENT, hbeat('COMPLETED', pid=101, exit_status=0), True, 'VANISHED'),
            (ALIVE, dict(hbeat(), schema='OTHER'), None, 'STALLED'),
            (ABSENT, None, True, 'VANISHED'),                      # artifact, no final beat
        ]
        for proc, hb, comp, want in cases:
            res = self.status(proc, hb, comp)
            self.assertEqual(res['status'], want, (proc, hb, comp, res))

    def test_details(self):
        res = self.status(EXITED, hbeat(age_s=3), False)
        self.assertEqual((res['process_exit_code'], res['heartbeat_age_s']), (4294967295, 3.0))
        res = self.status(REUSED, hbeat(), False)
        self.assertTrue(any(r.startswith('pid_reused') for r in res['reasons']))
        self.assertIsNone(res['process_exit_code'])
        res = self.status(ABSENT, None, True)
        self.assertIn('completion_artifact_present_but_no_final_heartbeat', res['reasons'])
        res = self.status(ALIVE, hbeat(age_s=2), stale_s=1.0)
        self.assertEqual(res['status'], 'STALLED')


class CompletionArtifactTests(unittest.TestCase):
    def test_specs(self):
        with tempdir() as d:
            raw = Path(d, 'a.raw')
            spec = lc.completion_spec('mcu', raw)
            self.assertFalse(lc.completion_present(spec))
            Path(str(raw) + '.meta.json').write_text('{}')
            self.assertTrue(lc.completion_present(spec))
            log = Path(d, 'h.log')
            spec = lc.completion_spec('host', log)
            self.assertFalse(lc.completion_present(spec))
            log.write_bytes(b'HQ1 seq=1 qpc=1 k=START x\nHQ1 seq=2 qpc=2 k=END reason=stop')
            self.assertFalse(lc.completion_present(spec))  # END line not terminated
            log.write_bytes(b'HQ1 seq=1 qpc=1 k=START x\nHQ1 seq=2 qpc=2 k=END reason=stop\n')
            self.assertTrue(lc.completion_present(spec))
            log.write_bytes(b'HQ1 seq=2 qpc=2 k=END reason=stop\nHQ1 seq=3 qpc=3 k=ERR x\n')
            self.assertFalse(lc.completion_present(spec))

    def test_commands_append_heartbeat_and_keep_existing_args(self):
        cmd = lc.build_command('mcu', 'o.raw', 'o.flag', 'o.hb', 600, serial='SN',
                               await_reenumeration_s=120.0, python='py')
        self.assertEqual(cmd[2:], ['--serial', 'SN', '--out', 'o.raw', '--stop-file', 'o.flag',
                                   '--duration-s', '600', '--await-reenumeration-s', '120.0',
                                   '--heartbeat-file', 'o.hb'])
        cmd = lc.build_command('host', 'h.log', 'h.flag', 'h.hb', 60, device=r'\\?\HID#x&y')
        self.assertEqual(cmd[1:], ['--device', r'\\?\HID#x&y', '--out', 'h.log', '--duration-s',
                                   '60', '--stop-file', 'h.flag', '--heartbeat-file', 'h.hb'])
        self.assertTrue(cmd[0].endswith(os.path.join('cq_rawinput_stop', 'cq_rawinput.exe')))
        for bad in (dict(recorder='mcu'), dict(recorder='host'), dict(recorder='x')):
            with self.assertRaises(lc.LaunchError):
                lc.build_command(bad['recorder'], 'o', 'f', 'h', 5)


@unittest.skipUnless(WINDOWS, 'Windows process APIs')
class ProcessQueryTests(unittest.TestCase):
    def test_self_exited_child_and_absent(self):
        me = lc.query_process(os.getpid())
        self.assertEqual(me['state'], 'alive')
        self.assertIsInstance(me['creation_filetime'], int)
        self.assertEqual(lc.query_process(os.getpid())['creation_filetime'],
                         me['creation_filetime'])
        p = subprocess.Popen([sys.executable, '-c', 'raise SystemExit(7)'])
        p.wait()
        info = lc.query_process(p.pid)  # our Popen handle keeps the process object
        self.assertEqual((info['state'], info['exit_code']), ('exited', 7))
        self.assertEqual(lc.query_process(0xFFFFFFF0)['state'], 'absent')
        self.assertIn('in_job', lc.job_info())


@unittest.skipUnless(WINDOWS, 'launcher is Windows-only')
class LauncherDummyTests(unittest.TestCase):
    """Starts only the synthetic dummy recorder (no hardware, no real recorder)."""

    def start_dummy(self, d, tag):
        out, flag = Path(d, tag + '.txt'), Path(d, tag + '.flag')
        code, res = lc.start('dummy', out, flag, 60, start_wait_s=10, stream=io.StringIO())
        self.addCleanup(self._reap, res.get('pid'))
        return code, res, lc.derived_paths(out)['pid_file'], out, flag

    @staticmethod
    def _reap(pid):  # test hygiene only, if an assertion failed mid-test
        if pid and lc.query_process(pid)['state'] == 'alive':
            os.kill(pid, signal.SIGTERM)

    def wait_gone(self, pid, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end and lc.query_process(pid)['state'] == 'alive':
            time.sleep(0.05)

    def test_start_status_stop_completed(self):
        with tempdir() as d:
            code, res, pid_file, out, flag = self.start_dummy(d, 'clean')
            self.assertEqual((code, res['status']), (0, 'RUNNING'), res)
            rec = json.loads(pid_file.read_text())
            self.assertEqual((rec['schema'], rec['recorder']), ('CQLAUNCH1', 'dummy'))
            self.assertIsInstance(rec['creation_filetime'], int)
            self.assertIn('--heartbeat-file', rec['command'])
            self.assertTrue(int(rec['creation_flags'], 16) & lc.CREATE_NO_WINDOW)
            self.assertEqual(lc.status_of(pid_file)['status'], 'RUNNING')
            far = int(time.time() * 1000) + 60000
            self.assertEqual(lc.status_of(pid_file, now_epoch_ms=far)['status'], 'STALLED')
            forged = Path(d, 'forged.pid.json')
            forged.write_text(json.dumps(dict(rec, creation_filetime=rec['creation_filetime'] + 1)))
            self.assertEqual(lc.status_of(forged)['status'], 'VANISHED')  # PID-reuse guard
            buf = io.StringIO()
            self.assertEqual(lc.stop(pid_file, timeout_s=15, stream=buf), 0, buf.getvalue())
            self.assertTrue(flag.exists())
            res = lc.status_of(pid_file)
            self.assertEqual((res['status'], res['exit_status']), ('COMPLETED', 0), res)
            self.assertTrue(res['completion_artifact_present'])
            self.assertTrue(out.read_text().endswith('END reason=stop lines=%d\n'
                                                     % res['heartbeat']['lines']))
            self.assertEqual(lc.status([pid_file], stream=io.StringIO()), 0)

    def test_killed_recorder_is_vanished_and_stop_does_not_create_flag(self):
        with tempdir() as d:
            code, res, pid_file, out, flag = self.start_dummy(d, 'killed')
            self.assertEqual(res['status'], 'RUNNING', res)
            os.kill(res['pid'], signal.SIGTERM)  # Windows: TerminateProcess (uncatchable)
            self.wait_gone(res['pid'])
            res = lc.status_of(pid_file)
            self.assertEqual(res['status'], 'VANISHED', res)
            self.assertFalse(res['completion_artifact_present'])
            self.assertEqual(lc.stop(pid_file, timeout_s=1, stream=io.StringIO()), 2)
            self.assertFalse(flag.exists())
            self.assertEqual(lc.status([pid_file], stream=io.StringIO()), 2)

    def test_start_refuses_existing_paths(self):
        with tempdir() as d:
            Path(d, 'x.txt.heartbeat.json').write_text('{}')
            with self.assertRaises(lc.LaunchError):
                lc.start('dummy', Path(d, 'x.txt'), Path(d, 'x.flag'), 5, stream=io.StringIO())
            self.assertFalse(Path(d, 'x.txt.pid.json').exists())


if __name__ == '__main__':
    unittest.main()
