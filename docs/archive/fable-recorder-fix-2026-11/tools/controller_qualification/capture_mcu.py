"""Bounded raw serial capture (CQCAP2); no writes, explicit reset, or reconnect.

Requires the already installed pyserial. Human readiness must precede launch.
Opens only the exact USB serial identity once; DTR/RTS are set false before
open. Opening/closing a serial driver may still affect hardware: no no-reset
claim. Never writes to the port, never reopens it, never controls power.

Evidence layout (both created exclusively; never overwritten):
  OUT          exact bytes received, in order, including any preamble, partial
               lines and bytes read after the stop boundary. Nothing is added.
  OUT.meta.json  capture metadata written after the port is closed: size and
               SHA-256 of OUT, stop request offset, stop boundary offset, read
               errors, timing. complete=true only for an orderly stop at a full
               'QT1 ... k=CNT ...' line that ended after the stop request.
The session boundary (fresh BOOT) and every content check are made offline by
cq_session.py; this tool never edits, salvages or appends to the byte stream.
Exit status 0 only for complete=true.
"""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import time

SCHEMA = 'CQCAP2'
READ_SIZE = 8192
MAX_PENDING = 65536   # bytes of one unterminated line kept for boundary scanning
STOP_GRACE_S = 3.0    # after the stop request, wait this long for a CNT boundary
USB_VID, USB_PID = 0x303A, 0x1001


def is_cnt_line(line):
    """Boundary candidate only; cq_session.py validates content and CRC."""
    return line.startswith(b'QT1 ') and b' k=CNT ' in line


def capture(port, raw_out, *, duration_s, stop_requested, clock=time.monotonic,
            max_pending=MAX_PENDING, grace_s=STOP_GRACE_S, read_size=READ_SIZE):
    """Reads port until an orderly CNT boundary or an error; returns metadata.

    Every chunk is written and flushed to raw_out before it is scanned. Memory
    is bounded by max_pending (the current unterminated line only).
    """
    sha = hashlib.sha256()
    offset = 0
    pending = bytearray()
    started = clock()
    deadline = started + duration_s
    meta = {'stop_request_offset': None, 'stop_request_reason': None,
            'boundary_end_offset': None, 'errors': [], 'chunks': 0,
            'empty_reads': 0, 'max_pending': 0}
    stop_at = None
    try:
        while True:
            now = clock()
            if stop_at is None:
                reason = 'duration' if now >= deadline else (
                    'stop_file' if stop_requested() else None)
                if reason is not None:
                    stop_at = now
                    meta['stop_request_offset'] = offset
                    meta['stop_request_reason'] = reason
            elif now - stop_at > grace_s:
                meta['errors'].append({'kind': 'no_cnt_boundary_within_grace',
                                       'offset': offset})
                break
            data = port.read(read_size)
            if not isinstance(data, (bytes, bytearray)):
                meta['errors'].append({'kind': 'read_returned_non_bytes', 'offset': offset})
                break
            if not data:
                meta['empty_reads'] += 1
                continue
            raw_out.write(data)
            raw_out.flush()
            sha.update(data)
            meta['chunks'] += 1
            chunk_start = offset
            offset += len(data)
            # Scan complete lines in this chunk for the stop boundary.
            pos = 0
            found = False
            while True:
                nl = data.find(b'\n', pos)
                if nl < 0:
                    pending.extend(data[pos:])
                    break
                line = bytes(pending) + bytes(data[pos:nl])
                pending.clear()
                line_end = chunk_start + nl + 1
                pos = nl + 1
                if (stop_at is not None and line_end > meta['stop_request_offset']
                        and is_cnt_line(line)):
                    meta['boundary_end_offset'] = line_end
                    found = True
                    break
            meta['max_pending'] = max(meta['max_pending'], len(pending))
            if found:
                break
            if len(pending) > max_pending:
                meta['errors'].append({'kind': 'line_exceeds_bound', 'offset': offset,
                                       'bound': max_pending})
                break
    except KeyboardInterrupt:
        meta['errors'].append({'kind': 'interrupted', 'offset': offset})
    except Exception as exc:  # serial/IO failure: recorded, never retried
        meta['errors'].append({'kind': 'exception', 'offset': offset,
                               'type': type(exc).__name__, 'message': str(exc)[:500]})
    meta['raw_size'] = offset
    meta['raw_sha256'] = sha.hexdigest()
    meta['bytes_after_boundary'] = (None if meta['boundary_end_offset'] is None
                                    else offset - meta['boundary_end_offset'])
    meta['elapsed_s'] = round(clock() - started, 6)
    meta['complete'] = not meta['errors'] and meta['boundary_end_offset'] is not None
    return meta


def finish(raw_path, meta_path, meta, raw_out):
    """fsyncs raw, re-hashes it from disk, then writes metadata exclusively."""
    try:
        raw_out.flush()
        os.fsync(raw_out.fileno())
    except OSError as exc:
        meta['errors'].append({'kind': 'raw_fsync_failed', 'message': str(exc)[:500]})
    sha = hashlib.sha256()
    size = 0
    with raw_path.open('rb') as f:
        for block in iter(lambda: f.read(1 << 20), b''):
            sha.update(block)
            size += len(block)
    if size != meta['raw_size'] or sha.hexdigest() != meta['raw_sha256']:
        meta['errors'].append({'kind': 'raw_file_mismatch', 'disk_size': size,
                               'disk_sha256': sha.hexdigest()})
    meta['complete'] = not meta['errors'] and meta['boundary_end_offset'] is not None
    with meta_path.open('x', encoding='utf-8') as f:
        json.dump(meta, f, indent=1, sort_keys=True)
        f.write('\n')
        f.flush()
        os.fsync(f.fileno())


def matching_ports(list_ports, serial_number):
    return [p for p in list_ports.comports() if p.serial_number == serial_number
            and p.vid == USB_VID and p.pid == USB_PID]


def await_reenumeration(list_ports, serial_number, timeout_s, poll_s=0.02,
                        clock=time.monotonic, sleep=time.sleep, stable_s=0.5):
    """Read-only enumeration: requires present -> absent -> present (the human
    reset) within timeout_s, then a stable port identity for stable_s. Enumeration
    can precede Windows port readiness; this delay mitigates that race but is not
    a guarantee. There is still exactly one open attempt, never an open retry."""
    end = clock() + timeout_s
    state = 'need_present'
    stable_since, candidate = None, None
    while clock() < end:
        ports = matching_ports(list_ports, serial_number)
        n = len(ports)
        if n > 1:
            raise RuntimeError('identity matches more than one port')
        if state == 'need_present' and n == 1:
            state = 'need_absent'
            print('Port present. Unplug ESP32 USB for 5 seconds, then reconnect; keep controls released.', flush=True)
        elif state == 'need_absent' and n == 0:
            state = 'need_reappear'
        elif state == 'need_reappear':
            if n != 1:
                stable_since, candidate = None, None
            elif candidate != ports[0].device:
                candidate, stable_since = ports[0].device, clock()
            elif clock() - stable_since >= stable_s:
                return ports[0]
        sleep(poll_s)
    raise RuntimeError('re-enumeration not observed (state=%s); nothing opened' % state)


def main(argv=None):
    import serial
    from serial.tools import list_ports
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--serial', required=True, help='exact USB serial number')
    ap.add_argument('--out', required=True, type=Path)
    ap.add_argument('--stop-file', required=True, type=Path)
    ap.add_argument('--duration-s', required=True, type=int)
    ap.add_argument('--await-reenumeration-s', type=float, default=None,
                    help='wait (read-only) for the port to vanish and reappear after a '
                         'human reset before opening it once')
    args = ap.parse_args(argv)
    meta_path = Path(str(args.out) + '.meta.json')
    if not 1 <= args.duration_s <= 10800 or args.stop_file.exists():
        ap.error('duration must be 1..10800; stop file must not already exist')
    if args.out.exists() or meta_path.exists():
        ap.error('output or metadata file already exists')
    if args.await_reenumeration_s is not None:
        if not 1 <= args.await_reenumeration_s <= 120:
            ap.error('--await-reenumeration-s must be 1..120')
        try:
            info = await_reenumeration(list_ports, args.serial, args.await_reenumeration_s)
        except RuntimeError as exc:
            ap.error(str(exc))
        open_mode = 'await_reenumeration'
    else:
        ports = matching_ports(list_ports, args.serial)
        if len(ports) != 1:
            ap.error('exact USB identity must match one currently present port')
        info = ports[0]
        open_mode = 'immediate'
    port = serial.Serial(port=None, baudrate=115200, timeout=0.2)
    port.dtr = False
    port.rts = False
    port.port = info.device
    header = {'schema': SCHEMA, 'device': info.device, 'usb_serial': args.serial,
              'vid': USB_VID, 'pid': USB_PID, 'open_mode': open_mode,
              'duration_s': args.duration_s, 'raw_file': args.out.name,
              'started_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
              'read_size': READ_SIZE, 'max_pending_bound': MAX_PENDING,
              'stop_grace_s': STOP_GRACE_S}
    with args.out.open('xb') as raw_out:
        try:
            port.open()
        except Exception as exc:
            meta = {'raw_size': 0, 'raw_sha256': hashlib.sha256().hexdigest(),
                    'boundary_end_offset': None, 'complete': False,
                    'errors': [{'kind': 'open_failed', 'type': type(exc).__name__,
                                'message': str(exc)[:500]}]}
        else:
            print('Capturing', port.port, 'to', args.out, flush=True)
            try:
                meta = capture(port, raw_out, duration_s=args.duration_s,
                               stop_requested=args.stop_file.exists)
            finally:
                try:
                    port.close()
                except Exception as exc:
                    meta.setdefault('errors', []).append(
                        {'kind': 'close_failed', 'message': str(exc)[:500]})
        meta.update(header)
        meta['ended_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        finish(args.out, meta_path, meta, raw_out)
    print('complete' if meta['complete'] else 'INCOMPLETE', 'metadata:', meta_path, flush=True)
    return 0 if meta['complete'] else 2


if __name__ == '__main__':
    raise SystemExit(main())
