"""Recorder lifetime support for the controller-qualification recorders.

OPERATIONAL STATUS ONLY. Nothing written by this module is capture evidence:
heartbeat files, PID/launch records and console logs never replace, amend or
validate the CQCAP2 raw+metadata pair or the HQ1 host log (with its END line).
A COMPLETED status only means "the recorder finalized through its own code
path"; capture validity is still decided by cq_session.py / cq.py alone.

Pieces (stdlib only; Windows process APIs through ctypes):
  Heartbeat     small JSON file next to a recorder output, replaced atomically
                (write <hb>.tmp, then os.replace) about every HEARTBEAT_INTERVAL_S
                with a monotonically increasing seq, UTC time, counters and
                state. The final state (COMPLETED / EXITED + exit status) is
                written only after the recorder's own completion artifact is on
                disk (metadata / END line). Write failures are counted, never
                raised: a heartbeat problem must never affect a capture.
  Termination   polite-termination flag: SIGBREAK/SIGTERM handlers and, on
                Windows, a console control handler which, for CTRL_CLOSE /
                CTRL_LOGOFF / CTRL_SHUTDOWN, waits (bounded, the system ends the
                process about 5 s after a close event anyway) for finalization.
                Ctrl+C keeps Python's own KeyboardInterrupt path. TerminateProcess
                (Stop-Process, taskkill /F, closing a kill-on-close job) cannot
                be caught by any process: that case is what the heartbeat plus
                the VANISHED status exist for.
  classify()    pure status classification: RUNNING (pid alive, same process
                creation time, heartbeat fresh), STALLED (alive, heartbeat stale
                or missing), VANISHED (process gone or PID reused, no final
                heartbeat), COMPLETED (final heartbeat COMPLETED), plus EXITED
                (recorder ended through its own code without a completion
                artifact, e.g. port never opened) and UNKNOWN (cannot query).
  start/status/stop  the detached launcher behind cq_launch.ps1 (Windows only).

CLI (normally through cq_launch.ps1, same folder):
  python cq_lifecycle.py start --recorder {mcu,host,dummy} --out OUT --stop-file FLAG
         --duration-s N [--serial SN] [--await-reenumeration-s S] [--device PATH]
         [--exe HOST_EXE] [--python RECORDER_PYTHON] [--start-wait-s 10]
  python cq_lifecycle.py status (--out OUT ... | --pid-file P ... | --dir DIR) [--json]
  python cq_lifecycle.py stop (--out OUT | --pid-file P) [--timeout-s 30]
Exit status: 0 = every recorder RUNNING (start/status) or COMPLETED with exit 0
(status/stop); 2 = any other status; 1 = launcher usage/precondition error.
stop never kills: it creates the recorder's existing stop flag and waits.
"""
import argparse
import datetime
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import threading
import time
import warnings

HEARTBEAT_SCHEMA = 'CQHB1'
LAUNCH_SCHEMA = 'CQLAUNCH1'
HEARTBEAT_INTERVAL_S = 1.0   # design choice: >= 5 beats inside the stale limit
STALE_S = 5.0                # a live heartbeat older than this means STALLED
FINALIZE_STALE_S = 60.0      # FINALIZING: capture_mcu fsyncs and re-hashes the raw file
FINAL_STATES = ('COMPLETED', 'EXITED')
NOTE = 'operational status only; not capture evidence'

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
CAPTURE_MCU = HERE / 'capture_mcu.py'
DUMMY_RECORDER = HERE / 'cq_dummy_recorder.py'
DEFAULT_HOST_EXE = REPO / 'build' / 'cq_rawinput_stop' / 'cq_rawinput.exe'
RECORDERS = ('mcu', 'host', 'dummy')

# Windows constants (winbase.h / winnt.h / wincon.h).
CREATE_NEW_PROCESS_GROUP = 0x00000200
CREATE_BREAKAWAY_FROM_JOB = 0x01000000
CREATE_NO_WINDOW = 0x08000000
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
SYNCHRONIZE = 0x00100000
WAIT_OBJECT_0 = 0x0
WAIT_TIMEOUT = 0x102
ERROR_ACCESS_DENIED = 5
ERROR_INVALID_PARAMETER = 87
JOB_OBJECT_LIMIT_BREAKAWAY_OK = 0x800
JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK = 0x1000
JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x2000
CTRL_EVENTS = {0: 'CTRL_C_EVENT', 1: 'CTRL_BREAK_EVENT', 2: 'CTRL_CLOSE_EVENT',
               5: 'CTRL_LOGOFF_EVENT', 6: 'CTRL_SHUTDOWN_EVENT'}
CLOSE_EVENTS = (2, 5, 6)
CLOSE_WAIT_S = 4.5


class LaunchError(Exception):
    """Launcher precondition failure (nothing was started)."""


def iso_utc(epoch_s):
    return (datetime.datetime.fromtimestamp(epoch_s, datetime.timezone.utc)
            .isoformat(timespec='milliseconds').replace('+00:00', 'Z'))


def filetime_to_iso(ft):
    return None if ft is None else iso_utc((ft - 116444736000000000) / 1e7)


class Heartbeat:
    """Atomically replaced JSON status file; never raises from beat()/final()."""

    def __init__(self, path, recorder, interval_s=HEARTBEAT_INTERVAL_S,
                 clock=time.monotonic, wall=time.time, pid=None):
        self.path = Path(path)
        self.tmp = Path(str(path) + '.tmp')
        self.recorder = recorder
        self.interval_s = interval_s
        self.clock, self.wall = clock, wall
        self.pid = os.getpid() if pid is None else pid
        self.seq = 0
        self.failures = 0
        self.last_error = None
        self.closed = False
        self._t0 = clock()
        self._next = None

    def beat(self, state, force=False, **fields):
        """Writes when due (or forced). Returns True only if a file was written."""
        if self.closed:
            return False
        now = self.clock()
        if not force and self._next is not None and now < self._next:
            return False
        self._next = now + self.interval_s
        return self._write(state, fields, now)

    def final(self, state, exit_status, attempts=20, retry_delay_s=0.05,
              sleep=time.sleep, **fields):
        """Last write; retried briefly (a reader may hold the target open)."""
        if state not in FINAL_STATES:
            raise ValueError('final heartbeat state must be one of %s' % (FINAL_STATES,))
        fields = dict(fields, exit_status=exit_status)
        ok = False
        for i in range(attempts):
            if self._write(state, fields, self.clock()):
                ok = True
                break
            if i + 1 < attempts:
                sleep(retry_delay_s)
        self.closed = True
        return ok

    def _write(self, state, fields, now):
        self.seq += 1  # per attempt: a gap shows a failed write
        try:
            wall = self.wall()
            doc = {'schema': HEARTBEAT_SCHEMA, 'recorder': self.recorder, 'pid': self.pid,
                   'seq': self.seq, 'utc': iso_utc(wall), 'utc_epoch_ms': int(wall * 1000),
                   'elapsed_s': round(now - self._t0, 3), 'state': state,
                   'interval_s': self.interval_s, 'heartbeat_write_failures': self.failures,
                   'exit_status': None, 'note': NOTE}
            doc.update(fields)
            data = (json.dumps(doc, sort_keys=True) + '\n').encode('utf-8')
            with open(self.tmp, 'wb') as f:
                f.write(data)
            os.replace(self.tmp, self.path)
            return True
        except Exception as exc:  # operational only: count, never propagate
            self.failures += 1
            self.last_error = '%s: %s' % (type(exc).__name__, str(exc)[:200])
            return False


class Termination:
    """Callable flag: returns the first polite-termination reason, else None."""

    def __init__(self, close_wait_s=CLOSE_WAIT_S):
        self.reason = None
        self.close_wait_s = close_wait_s
        self.finalized = threading.Event()
        self._signals = []
        self._console_cb = None

    def __call__(self):
        return self.reason

    def request(self, reason):
        if self.reason is None:
            self.reason = reason

    def done(self):
        """Releases a console close/logoff/shutdown handler waiting for finalization."""
        self.finalized.set()

    def _on_signal(self, signum, _frame):
        try:
            name = signal.Signals(signum).name
        except ValueError:
            name = 'signal_%d' % signum
        self.request(name)

    def console_event(self, ctrl_type):
        """Windows HandlerRoutine body. False passes CTRL_C/CTRL_BREAK on to the
        C runtime, i.e. to KeyboardInterrupt and the SIGBREAK handler."""
        if ctrl_type in CLOSE_EVENTS:
            self.request(CTRL_EVENTS[ctrl_type])
            self.finalized.wait(self.close_wait_s)
            return True
        return False

    def install(self):
        """Main thread only. Installs SIGBREAK/SIGTERM and the console handler."""
        for name in ('SIGBREAK', 'SIGTERM'):
            sig = getattr(signal, name, None)
            if sig is None:
                continue
            try:
                self._signals.append((sig, signal.signal(sig, self._on_signal)))
            except (OSError, ValueError, RuntimeError):
                pass
        if os.name == 'nt':
            try:
                k, ctypes, _wintypes, proto = _kernel32()
                cb = proto(lambda t: bool(self.console_event(t)))
                if k.SetConsoleCtrlHandler(cb, True):
                    self._console_cb = cb  # keep the callback alive
            except Exception:
                self._console_cb = None
        return self

    def uninstall(self):
        for sig, prev in reversed(self._signals):
            try:
                signal.signal(sig, prev)
            except (OSError, ValueError, RuntimeError, TypeError):
                pass
        self._signals = []
        if self._console_cb is not None:
            try:
                _kernel32()[0].SetConsoleCtrlHandler(self._console_cb, False)
            except Exception:
                pass
            self._console_cb = None

    @property
    def console_handler_installed(self):
        return self._console_cb is not None


# --- Windows process queries -------------------------------------------------

_K32 = None


def _kernel32():
    global _K32
    if os.name != 'nt':
        raise NotImplementedError('recorder process queries are implemented for Windows only')
    if _K32 is None:
        import ctypes
        from ctypes import wintypes
        k = ctypes.WinDLL('kernel32', use_last_error=True)
        proto = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.DWORD)
        k.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        k.OpenProcess.restype = wintypes.HANDLE
        k.CloseHandle.argtypes = [wintypes.HANDLE]
        k.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
        k.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        k.WaitForSingleObject.restype = wintypes.DWORD
        k.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        k.GetCurrentProcess.restype = wintypes.HANDLE
        k.IsProcessInJob.argtypes = [wintypes.HANDLE, wintypes.HANDLE,
                                     ctypes.POINTER(wintypes.BOOL)]
        k.QueryInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p,
                                                wintypes.DWORD, ctypes.c_void_p]
        k.SetConsoleCtrlHandler.argtypes = [proto, wintypes.BOOL]
        _K32 = (k, ctypes, wintypes, proto)
    return _K32


def _probe_handle(h):
    k, ctypes, wintypes, _ = _kernel32()
    times = [wintypes.FILETIME() for _ in range(4)]
    creation = None
    if k.GetProcessTimes(h, *[ctypes.byref(t) for t in times]):
        creation = (times[0].dwHighDateTime << 32) | times[0].dwLowDateTime
    r = k.WaitForSingleObject(h, 0)
    if r == WAIT_TIMEOUT:
        return {'state': 'alive', 'creation_filetime': creation, 'exit_code': None}
    if r == WAIT_OBJECT_0:
        code = wintypes.DWORD()
        ok = k.GetExitCodeProcess(h, ctypes.byref(code))
        return {'state': 'exited', 'creation_filetime': creation,
                'exit_code': code.value if ok else None}
    return {'state': 'unknown', 'creation_filetime': creation, 'exit_code': None,
            'error': ctypes.get_last_error()}


def _open(pid):
    k, ctypes, _, _ = _kernel32()
    h = k.OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, False, int(pid))
    return h, (0 if h else ctypes.get_last_error())


def query_process(pid):
    """-> {'state': alive|exited|absent|unknown, 'creation_filetime', 'exit_code'}.
    'exited' is only visible while some handle still references the process."""
    k = _kernel32()[0]
    h, err = _open(pid)
    if not h:
        if err == ERROR_INVALID_PARAMETER:
            return {'state': 'absent', 'creation_filetime': None, 'exit_code': None}
        return {'state': 'unknown', 'creation_filetime': None, 'exit_code': None, 'error': err}
    try:
        return _probe_handle(h)
    finally:
        k.CloseHandle(h)


def job_info():
    """Immediate job of this process: membership and the limits that matter."""
    k, ctypes, wintypes, _ = _kernel32()

    class Basic(ctypes.Structure):
        _fields_ = [('a', ctypes.c_int64), ('b', ctypes.c_int64), ('LimitFlags', wintypes.DWORD),
                    ('c', ctypes.c_size_t), ('d', ctypes.c_size_t), ('e', wintypes.DWORD),
                    ('f', ctypes.c_size_t), ('g', wintypes.DWORD), ('h', wintypes.DWORD)]

    class Ext(ctypes.Structure):
        _fields_ = [('Basic', Basic), ('Io', ctypes.c_uint64 * 6), ('m', ctypes.c_size_t * 4)]

    r = wintypes.BOOL()
    if not k.IsProcessInJob(k.GetCurrentProcess(), None, ctypes.byref(r)):
        return {'in_job': None, 'error': ctypes.get_last_error()}
    out = {'in_job': bool(r.value)}
    if r.value:
        ext = Ext()
        if k.QueryInformationJobObject(None, 9, ctypes.byref(ext), ctypes.sizeof(ext), None):
            f = ext.Basic.LimitFlags
            out.update(limit_flags='0x%x' % f,
                       kill_on_job_close=bool(f & JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE),
                       breakaway_ok=bool(f & JOB_OBJECT_LIMIT_BREAKAWAY_OK),
                       silent_breakaway_ok=bool(f & JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK))
        else:
            out['limits_error'] = ctypes.get_last_error()
    return out


def process_in_job(pid):
    k, ctypes, wintypes, _ = _kernel32()
    h, _err = _open(pid)
    if not h:
        return None
    try:
        r = wintypes.BOOL()
        return bool(r.value) if k.IsProcessInJob(h, None, ctypes.byref(r)) else None
    finally:
        k.CloseHandle(h)


# --- Classification (pure) -----------------------------------------------------

def classify(record, proc, heartbeat, now_epoch_ms, completion_present=None,
             stale_s=STALE_S, finalize_stale_s=FINALIZE_STALE_S):
    """record: launch record (pid, creation_filetime); proc: query_process() result
    or None; heartbeat: parsed heartbeat dict or None; completion_present: True /
    False / None (unknown) for the recorder's own completion artifact."""
    reasons = []
    res = {'status': None, 'reasons': reasons, 'heartbeat_state': None, 'heartbeat_seq': None,
           'heartbeat_age_s': None, 'exit_status': None, 'process_state': None,
           'process_exit_code': None, 'completion_artifact_present': completion_present}
    pid = record.get('pid')
    hb = heartbeat if isinstance(heartbeat, dict) else None
    if hb is not None and hb.get('schema') != HEARTBEAT_SCHEMA:
        reasons.append('heartbeat_schema_unknown')
        hb = None
    if hb is not None and hb.get('pid') != pid:
        reasons.append('heartbeat_pid_mismatch')
        hb = None
    if hb is not None:
        res['heartbeat_state'] = hb.get('state')
        res['heartbeat_seq'] = hb.get('seq')
        res['exit_status'] = hb.get('exit_status')
        t = hb.get('utc_epoch_ms')
        if isinstance(t, (int, float)) and not isinstance(t, bool):
            res['heartbeat_age_s'] = round((now_epoch_ms - t) / 1000.0, 3)
    proc = proc or {'state': 'unknown'}
    state = proc.get('state', 'unknown')
    if state in ('alive', 'exited'):
        created = proc.get('creation_filetime')
        if created is None or created != record.get('creation_filetime'):
            reasons.append('pid_reused_or_unverifiable: process creation time differs from launch record')
            state = 'absent'
        elif state == 'exited':
            res['process_exit_code'] = proc.get('exit_code')
    res['process_state'] = state
    final = res['heartbeat_state'] if res['heartbeat_state'] in FINAL_STATES else None
    if final == 'COMPLETED':
        if completion_present is False:
            reasons.append('final_heartbeat_but_completion_artifact_missing')
            res['status'] = 'UNKNOWN'
        else:
            if completion_present is None:
                reasons.append('completion_artifact_not_checked')
            res['status'] = 'COMPLETED'
    elif final == 'EXITED':
        res['status'] = 'EXITED'
    elif state == 'alive':
        age = res['heartbeat_age_s']
        limit = finalize_stale_s if res['heartbeat_state'] == 'FINALIZING' else stale_s
        if hb is None:
            reasons.append('no_heartbeat')
        elif age is None:
            reasons.append('heartbeat_time_missing')
        elif age > limit:
            reasons.append('heartbeat_stale: %.1f s > %.1f s' % (age, limit))
        elif age < -stale_s:
            reasons.append('heartbeat_time_in_future: %.1f s' % age)
        else:
            res['status'] = 'RUNNING'
        if res['status'] is None:
            res['status'] = 'STALLED'
    elif state == 'unknown':
        reasons.append('process_query_failed')
        res['status'] = 'UNKNOWN'
    else:
        reasons.append('process_gone_without_final_heartbeat')
        if completion_present:
            reasons.append('completion_artifact_present_but_no_final_heartbeat')
        res['status'] = 'VANISHED'
    return res


# --- Files ---------------------------------------------------------------------

def derived_paths(out):
    s = str(out)
    return {'pid_file': Path(s + '.pid.json'), 'heartbeat_file': Path(s + '.heartbeat.json'),
            'console_log': Path(s + '.console.txt')}


def read_json(path, attempts=5, delay_s=0.02):
    """-> (obj or None, problem or None); 'missing' when the file does not exist."""
    problem = None
    for i in range(attempts):
        try:
            with open(path, 'rb') as f:
                data = f.read(1 << 20)
            return json.loads(data.decode('utf-8')), None
        except FileNotFoundError:
            return None, 'missing'
        except PermissionError as exc:  # transient during an atomic replace
            problem = 'unreadable: %s' % exc
            time.sleep(delay_s)
        except (OSError, ValueError) as exc:
            return None, 'unreadable: %s' % str(exc)[:200]
    return None, problem


def completion_spec(recorder, out):
    if recorder == 'mcu':
        return {'kind': 'file_exists', 'path': str(out) + '.meta.json'}
    if recorder == 'host':
        return {'kind': 'last_line_contains', 'path': str(out), 'text': ' k=END '}
    return {'kind': 'last_line_contains', 'path': str(out), 'text': 'END reason='}


def completion_present(spec):
    """True/False, or None when it cannot be determined."""
    if not isinstance(spec, dict):
        return None
    path = Path(spec.get('path', ''))
    if spec.get('kind') == 'file_exists':
        return path.is_file()
    if spec.get('kind') == 'last_line_contains':
        try:
            with open(path, 'rb') as f:
                f.seek(0, os.SEEK_END)
                size = f.tell()
                f.seek(max(0, size - 4096))
                tail = f.read()
        except FileNotFoundError:
            return False
        except OSError:
            return None
        if not tail.endswith(b'\n'):
            return False
        return spec.get('text', '').encode('utf-8') in tail[:-1].split(b'\n')[-1]
    return None


def _tail_line(path, limit=300):
    try:
        with open(path, 'rb') as f:
            f.seek(0, os.SEEK_END)
            f.seek(max(0, f.tell() - 4096))
            lines = [x for x in f.read().decode('utf-8', 'replace').splitlines() if x.strip()]
        return lines[-1][:limit] if lines else None
    except OSError:
        return None


def build_command(recorder, out, stop_file, heartbeat_file, duration_s, serial=None,
                  await_reenumeration_s=None, device=None, exe=None, python=None):
    out, stop_file, heartbeat_file = str(out), str(stop_file), str(heartbeat_file)
    dur = str(int(duration_s))
    if recorder == 'mcu':
        if not serial:
            raise LaunchError('--serial (exact USB serial number) is required for the mcu recorder')
        cmd = [python or sys.executable, str(CAPTURE_MCU), '--serial', serial, '--out', out,
               '--stop-file', stop_file, '--duration-s', dur]
        if await_reenumeration_s is not None:
            cmd += ['--await-reenumeration-s', str(await_reenumeration_s)]
        return cmd + ['--heartbeat-file', heartbeat_file]
    if recorder == 'host':
        if not device:
            raise LaunchError('--device (exact Raw Input device path) is required for the host recorder')
        return [str(exe or DEFAULT_HOST_EXE), '--device', device, '--out', out,
                '--duration-s', dur, '--stop-file', stop_file, '--heartbeat-file', heartbeat_file]
    if recorder == 'dummy':
        return [python or sys.executable, str(DUMMY_RECORDER), '--out', out,
                '--stop-file', stop_file, '--duration-s', dur, '--heartbeat-file', heartbeat_file]
    raise LaunchError('unknown recorder %r' % (recorder,))


def _abs(p):
    return Path(os.path.abspath(str(p)))


# --- Verbs ---------------------------------------------------------------------

def start(recorder, out, stop_file, duration_s, serial=None, await_reenumeration_s=None,
          device=None, exe=None, python=None, start_wait_s=10.0, stream=None):
    """Starts one recorder detached; returns (exit_code, status dict)."""
    stream = stream or sys.stdout
    out, stop_file = _abs(out), _abs(stop_file)
    paths = derived_paths(out)
    if not out.parent.is_dir() or not stop_file.parent.is_dir():
        raise LaunchError('output and stop-flag directories must already exist')
    if int(duration_s) <= 0:
        raise LaunchError('--duration-s must be positive')
    must_be_absent = [out, stop_file, paths['pid_file'], paths['heartbeat_file'],
                      Path(str(paths['heartbeat_file']) + '.tmp'), paths['console_log']]
    if recorder == 'mcu':
        must_be_absent.append(Path(str(out) + '.meta.json'))
    present = [str(p) for p in must_be_absent if os.path.lexists(str(p))]
    if present:
        raise LaunchError('must not already exist (use new names): ' + ', '.join(present))
    cmd = build_command(recorder, out, stop_file, paths['heartbeat_file'], duration_s,
                        serial=serial, await_reenumeration_s=await_reenumeration_s,
                        device=device, exe=exe, python=python)
    if not Path(cmd[0]).is_file() and recorder == 'host':
        raise LaunchError('host recorder executable not found: %s' % cmd[0])
    job = job_info()
    base = CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP
    attempts = ([(base | CREATE_BREAKAWAY_FROM_JOB, 'requested'), (base, 'refused_by_job')]
                if job.get('in_job') else [(base, 'not_in_job')])
    proc = None
    with open(str(paths['console_log']), 'xb') as console:
        for flags, breakaway in attempts:
            try:
                proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=console,
                                        stderr=subprocess.STDOUT, creationflags=flags,
                                        close_fds=True)
                break
            except OSError as exc:
                if (getattr(exc, 'winerror', None) == ERROR_ACCESS_DENIED
                        and flags & CREATE_BREAKAWAY_FROM_JOB):
                    continue
                raise LaunchError('recorder could not be started (%s); console log %s left '
                                  'in place' % (exc, paths['console_log']))
    # While `proc` holds its handle the PID cannot be reused: the creation time
    # read here is that of our child.
    info = query_process(proc.pid)
    record = {
        'schema': LAUNCH_SCHEMA, 'note': 'operational launch record; ' + NOTE,
        'recorder': recorder, 'pid': proc.pid,
        'creation_filetime': info.get('creation_filetime'),
        'process_start_utc': filetime_to_iso(info.get('creation_filetime')),
        'launched_utc': iso_utc(time.time()), 'launcher_pid': os.getpid(),
        'command': cmd, 'command_line': subprocess.list2cmdline(cmd), 'cwd': os.getcwd(),
        'out': str(out), 'stop_file': str(stop_file),
        'heartbeat_file': str(paths['heartbeat_file']), 'console_log': str(paths['console_log']),
        'completion': completion_spec(recorder, out),
        'creation_flags': '0x%08x' % flags, 'breakaway': breakaway,
        'launcher_job': job, 'child_in_job': process_in_job(proc.pid),
    }
    with open(str(paths['pid_file']), 'x', encoding='utf-8') as f:
        json.dump(record, f, indent=1, sort_keys=True)
        f.write('\n')
    deadline = time.monotonic() + start_wait_s
    while time.monotonic() < deadline and proc.poll() is None:
        if read_json(paths['heartbeat_file'])[0] is not None:
            break
        time.sleep(0.1)
    res = status_of(paths['pid_file'])  # still holding the handle: exit code visible
    with warnings.catch_warnings():
        warnings.simplefilter('ignore', ResourceWarning)
        del proc  # the recorder is meant to outlive us: this only closes our handle
    # A successful breakaway leaves the launcher's immediate job; IsProcessInJob may
    # still be TRUE for an outer job, which cannot be identified from here.
    if breakaway == 'refused_by_job':
        res['reasons'].append(
            ('WARNING: this job is KILL_ON_JOB_CLOSE and refused breakaway: the recorder '
             'stays in it and is terminated (VANISHED) when the job closes; launch from a '
             'context outside that job' if job.get('kill_on_job_close') else
             'note: breakaway refused; the recorder shares the launcher job (a job-wide '
             'termination would kill it)'))
    _print_status(res, stream, launch=record)
    return (0 if res['status'] == 'RUNNING' else 2), res


def status_of(pid_file, now_epoch_ms=None):
    pid_file = Path(pid_file)
    record, problem = read_json(pid_file)
    if not isinstance(record, dict) or record.get('schema') != LAUNCH_SCHEMA:
        return {'status': 'UNKNOWN', 'pid_file': str(pid_file),
                'reasons': ['pid_file_%s' % (problem or 'schema_unknown')]}
    proc = query_process(record['pid'])
    hb, hb_problem = read_json(record['heartbeat_file'])
    res = classify(record, proc, hb, int(time.time() * 1000) if now_epoch_ms is None
                   else now_epoch_ms, completion_present(record.get('completion')))
    if hb is None and hb_problem != 'missing':
        res['reasons'].append('heartbeat_%s' % hb_problem)
    res.update({'pid_file': str(pid_file), 'recorder': record.get('recorder'),
                'pid': record.get('pid'), 'out': record.get('out'),
                'stop_file': record.get('stop_file'), 'heartbeat': hb,
                'console_last_line': _tail_line(record.get('console_log', ''))})
    return res


def _print_status(res, stream, launch=None):
    w = stream.write
    w('[%s] %s  pid=%s  out=%s\n' % (res.get('recorder'), res['status'], res.get('pid'),
                                     res.get('out')))
    if launch is not None:
        job = launch['launcher_job']
        w('  launch: flags=%s breakaway=%s child_in_job=%s launcher_job=%s\n'
          % (launch['creation_flags'], launch['breakaway'], launch['child_in_job'],
             json.dumps(job, sort_keys=True)))
        w('  pid file: %s\n' % res.get('pid_file'))
    w('  heartbeat: state=%s seq=%s age_s=%s exit_status=%s\n'
      % (res.get('heartbeat_state'), res.get('heartbeat_seq'), res.get('heartbeat_age_s'),
         res.get('exit_status')))
    w('  process: %s exit_code=%s  completion_artifact_present=%s\n'
      % (res.get('process_state'), res.get('process_exit_code'),
         res.get('completion_artifact_present')))
    if res.get('reasons'):
        w('  reasons: %s\n' % '; '.join(res['reasons']))
    if res.get('console_last_line'):
        w('  console: %s\n' % res['console_last_line'])
    if res['status'] == 'COMPLETED':
        w('  (COMPLETED = recorder finalized itself; not a capture verdict - run the analyzer)\n')


def status(pid_files, as_json=False, stream=None):
    stream = stream or sys.stdout
    results = [status_of(p) for p in pid_files]
    if as_json:
        stream.write(json.dumps(results, indent=1, sort_keys=True, default=str) + '\n')
    else:
        for r in results:
            _print_status(r, stream)
    ok = results and all(r['status'] == 'RUNNING' or
                         (r['status'] == 'COMPLETED' and r.get('exit_status') == 0)
                         for r in results)
    return 0 if ok else 2


def stop(pid_file, timeout_s=30.0, stream=None):
    """Creates the recorder's stop flag and waits; never kills. -> exit code."""
    stream = stream or sys.stdout
    record, problem = read_json(pid_file)
    if not isinstance(record, dict) or record.get('schema') != LAUNCH_SCHEMA:
        stream.write('cannot read launch record %s (%s); nothing done\n' % (pid_file, problem))
        return 1
    k = _kernel32()[0]
    h, err = _open(record['pid'])
    exit_code = None
    try:
        info = _probe_handle(h) if h else {'state': 'absent'}
        ours = (info['state'] == 'alive'
                and info.get('creation_filetime') == record.get('creation_filetime'))
        if not h and err != ERROR_INVALID_PARAMETER:
            stream.write('cannot open recorder process (error %d); stop flag NOT created. '
                         'Create it manually only if intended.\n' % err)
        elif not ours:
            stream.write('recorder not running (or PID reused); stop flag NOT created\n')
        else:
            try:
                with open(record['stop_file'], 'x'):
                    pass
                stream.write('stop flag created: %s\n' % record['stop_file'])
            except FileExistsError:
                stream.write('stop flag already existed: %s\n' % record['stop_file'])
            r = k.WaitForSingleObject(h, int(max(0.0, timeout_s) * 1000))
            if r == WAIT_OBJECT_0:
                exit_code = _probe_handle(h).get('exit_code')
            else:
                stream.write('recorder still running after %.1f s; NOT killed. Re-run status/stop.\n'
                             % timeout_s)
    finally:
        if h:
            k.CloseHandle(h)
    res = status_of(pid_file)
    if exit_code is not None:
        res['process_exit_code'] = exit_code
        res['process_state'] = 'exited'
    _print_status(res, stream)
    stream.write('  process exit code: %s\n' % exit_code)
    ok = (res['status'] == 'COMPLETED' and res.get('exit_status') == 0 and exit_code == 0)
    return 0 if ok else 2


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='verb', required=True)
    s = sub.add_parser('start', help='start one recorder detached')
    s.add_argument('--recorder', required=True, choices=RECORDERS)
    s.add_argument('--out', required=True)
    s.add_argument('--stop-file', required=True)
    s.add_argument('--duration-s', required=True, type=int)
    s.add_argument('--serial')
    s.add_argument('--await-reenumeration-s', type=float)
    s.add_argument('--device')
    s.add_argument('--exe', help='host logger (default %s)' % DEFAULT_HOST_EXE)
    s.add_argument('--python', help='interpreter for capture_mcu.py (IDF Python with pyserial)')
    s.add_argument('--start-wait-s', type=float, default=10.0)
    q = sub.add_parser('status', help='classify recorders')
    q.add_argument('--out', action='append', default=[])
    q.add_argument('--pid-file', action='append', default=[])
    q.add_argument('--dir', help='every *.pid.json in this directory')
    q.add_argument('--json', action='store_true')
    t = sub.add_parser('stop', help='create the stop flag and wait (never kills)')
    t.add_argument('--out')
    t.add_argument('--pid-file')
    t.add_argument('--timeout-s', type=float, default=30.0)
    args = ap.parse_args(argv)
    try:
        if args.verb == 'start':
            code, _ = start(args.recorder, args.out, args.stop_file, args.duration_s,
                            serial=args.serial, await_reenumeration_s=args.await_reenumeration_s,
                            device=args.device, exe=args.exe, python=args.python,
                            start_wait_s=args.start_wait_s)
            return code
        if args.verb == 'status':
            files = [derived_paths(_abs(o))['pid_file'] for o in args.out]
            files += [Path(p) for p in args.pid_file]
            if args.dir:
                files += sorted(Path(args.dir).glob('*.pid.json'))
            if not files:
                ap.error('give --out, --pid-file or --dir')
            return status(files, as_json=args.json)
        if bool(args.out) == bool(args.pid_file):
            ap.error('give exactly one of --out or --pid-file')
        pid_file = args.pid_file or derived_paths(_abs(args.out))['pid_file']
        return stop(pid_file, timeout_s=args.timeout_s)
    except (LaunchError, NotImplementedError, OSError) as exc:
        sys.stderr.write('error: %s\n' % exc)
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
