"""SOFTWARE-TEST STAND-IN ONLY. Never a recorder, never evidence.

Mimics the recorder lifetime contract so cq_launch.ps1 / cq_lifecycle.py can be
exercised without a serial port, a mouse or any hardware: it writes synthetic
'DUMMY n=...' lines to a new file, keeps a heartbeat, honours an absent-at-launch
stop flag and its duration, handles polite termination like capture_mcu.py, and
ends with 'END reason=...' (fsynced) BEFORE its final COMPLETED heartbeat.
Exit 0 for stop/duration, 2 for a polite termination.
"""
import argparse
import os
from pathlib import Path
import sys
import time

try:
    import cq_lifecycle
except ImportError:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import cq_lifecycle


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--out', required=True, type=Path)
    ap.add_argument('--stop-file', required=True, type=Path)
    ap.add_argument('--duration-s', required=True, type=int)
    ap.add_argument('--heartbeat-file', type=Path)
    ap.add_argument('--line-interval-s', type=float, default=0.2)
    args = ap.parse_args(argv)
    for p in (args.out, args.stop_file, args.heartbeat_file):
        if p is not None and os.path.lexists(str(p)):
            ap.error('%s must not already exist' % p)
    term = cq_lifecycle.Termination().install()
    hb = (cq_lifecycle.Heartbeat(args.heartbeat_file, 'cq_dummy_recorder')
          if args.heartbeat_file else None)
    state, code, n, reason = 'EXITED', None, 0, None
    try:
        if hb:
            hb.beat('STARTING', force=True)
        deadline = time.monotonic() + args.duration_s
        with args.out.open('x', encoding='ascii') as f:
            while reason is None:
                if term():
                    reason = 'terminated:%s' % term()
                elif args.stop_file.exists():
                    reason = 'stop'
                elif time.monotonic() >= deadline:
                    reason = 'duration'
                else:
                    n += 1
                    f.write('DUMMY n=%d synthetic\n' % n)
                    f.flush()
                    if hb:
                        hb.beat('CAPTURING', lines=n)
                    time.sleep(args.line_interval_s)
            f.write('END reason=%s lines=%d\n' % (reason, n))
            f.flush()
            os.fsync(f.fileno())
        state = 'COMPLETED'
        code = 0 if reason in ('stop', 'duration') else 2
        print('dummy finished:', reason, flush=True)
        return code
    finally:
        if hb:
            hb.final(state, code, lines=n, end_reason=reason, termination=term())
        term.done()
        term.uninstall()


if __name__ == '__main__':
    raise SystemExit(main())
