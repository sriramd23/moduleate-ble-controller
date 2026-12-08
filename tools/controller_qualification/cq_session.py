"""Strict session extraction for CQCAP2 raw captures (offline, stdlib only).

Input: the exact raw bytes and the capture metadata written by capture_mcu.py.
The session is declared explicitly: it starts at the single fresh
'QT1 ls=1 k=BOOT' frame (after a human reset) and ends at the metadata stop
boundary, which must be a complete 'QT1 ... k=CNT ...' line. Bytes before the
BOOT frame are preamble: never analysed, reported with offset, size and
SHA-256 (they remain in the raw file). Bytes after the boundary are reported
likewise. Nothing inside the session is repaired or skipped:

  INVALID if the metadata is inconsistent with the raw bytes, the capture had
  any error or no orderly boundary; zero or several BOOT frames; a reset
  banner inside the session; a QT1/QTX1 marker anywhere but at a line start;
  non-printable bytes; a CR inside a trace frame; any lseq gap/repeat/regression;
  a QTX1 frame with a bad CRC or any transport loss (fail/part/rej/lost != 0);
  a final CNT not immediately preceded by a clean QTX1 frame.

Only after these checks pass are the QT1 lines handed to cq.analyze_mcu
together with the capture-level end marker that analyzer requires
('CQ_CAPTURE_END reason=complete'); the marker is derived from the verified
metadata, is never written to any evidence file, and is reported as such.
cq.analyze_mcu then applies its own CRC, producer gap/drop and tail checks.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import sys
import zlib

MAX_RAW_BYTES = 512 * 1024 * 1024
BOOT_RE = re.compile(rb'QT1 ls=(\d+) k=BOOT(?= |\n|$)')
QT1_RE = re.compile(r'^QT1 ls=([1-9][0-9]{0,9}) k=([A-Z]+)(?: |$)')
QTX_RE = re.compile(r'^(QTX1 ok=(\d+) fail=(\d+) part=(\d+) rej=(\d+) lost=(\d+) '
                    r'ff=(\d+) lf=(\d+)) crc=([0-9a-f]{8})$')
RESET_MARKERS = (b'ESP-ROM:', b'rst:0x')
CQ_END = 'CQ_CAPTURE_END reason=complete'
MAX_LISTED = 20


def _digest(b):
    return {'bytes': len(b), 'sha256': hashlib.sha256(b).hexdigest()}


def check_meta(raw, meta, reasons):
    if not isinstance(meta, dict) or meta.get('schema') != 'CQCAP2':
        reasons.append('meta_schema')
        return None
    if meta.get('raw_size') != len(raw):
        reasons.append('meta_raw_size_mismatch')
    if meta.get('raw_sha256') != hashlib.sha256(raw).hexdigest():
        reasons.append('meta_raw_sha256_mismatch')
    if not isinstance(meta.get('errors'), list) or meta['errors']:
        reasons.append('capture_errors')
    if meta.get('complete') is not True:
        reasons.append('capture_not_complete')
    end = meta.get('boundary_end_offset')
    req = meta.get('stop_request_offset')
    if (not isinstance(end, int) or isinstance(end, bool) or not 0 < end <= len(raw)
            or raw[end - 1:end] != b'\n'):
        reasons.append('stop_boundary_invalid')
        return None
    if not isinstance(req, int) or isinstance(req, bool) or not 0 <= req < end:
        reasons.append('stop_request_offset_invalid')
    if meta.get('bytes_after_boundary') != len(raw) - end:
        reasons.append('meta_after_boundary_mismatch')
    return end


def extract(raw, meta):
    """Returns a report dict; 'lines' (QT1 only) present only when structurally valid."""
    reasons = []
    rep = {'reasons': reasons}
    if len(raw) > MAX_RAW_BYTES:
        reasons.append('raw_exceeds_bound')
        return rep
    end = check_meta(raw, meta, reasons)
    if end is None:
        return rep
    rep['after_boundary'] = _digest(raw[end:])
    body = raw[:end]
    boots = list(BOOT_RE.finditer(body))
    rep['boot_frames'] = len(boots)
    if not boots:
        reasons.append('no_boot_frame')
        return rep
    if len(boots) > 1:
        reasons.append('multiple_boot_frames')
    start = boots[0].start()
    if boots[0].group(1) != b'1':
        reasons.append('boot_lseq_not_1')
    line_start = body.rfind(b'\n', 0, start) + 1
    rep['session_start_offset'] = start
    rep['preamble'] = _digest(body[:start])
    # The BOOT frame is an atomic ring-buffer item; stale partial bytes from an
    # earlier line may precede it on the same physical line. Declared, not hidden.
    rep['boot_joined_preamble_bytes'] = start - line_start
    session = body[start:]
    for m in RESET_MARKERS:
        if m in session:
            reasons.append('reset_banner_in_session')
            break
    bad = [i for i, c in enumerate(session) if not (32 <= c < 127 or c in (9, 10, 13, 27))]
    if bad:
        reasons.append('nonprintable_bytes_in_session')
        rep['first_nonprintable_offset'] = start + bad[0]
        return rep
    text = session.decode('ascii')
    lines = text.split('\n')
    assert lines[-1] == ''
    lines.pop()
    qt1, other, last_trace = [], [], []
    expect_ls = 1
    qtx_seen = 0
    for idx, line in enumerate(lines):
        if line.startswith('QT1 '):
            m = QT1_RE.match(line)
            if '\r' in line or 'QT1' in line[1:] or 'QTX1' in line or m is None:
                reasons.append('corrupt_trace_line:%d' % idx)
                continue
            ls = int(m.group(1))
            if ls != expect_ls:
                reasons.append('lseq_gap:%d->%d' % (expect_ls, ls))
            expect_ls = ls + 1
            if m.group(2) == 'BOOT' and idx != 0:
                reasons.append('boot_not_first')
            qt1.append(line)
            last_trace.append(('QT1', m.group(2)))
        elif line.startswith('QTX1 '):
            m = QTX_RE.match(line)
            if m is None or '\r' in line:
                reasons.append('corrupt_qtx_line:%d' % idx)
                continue
            if '%08x' % zlib.crc32(m.group(1).encode('ascii')) != m.group(9):
                reasons.append('qtx_crc:%d' % idx)
                continue
            qtx_seen += 1
            if any(int(m.group(i)) != 0 for i in (3, 4, 5, 6, 7, 8)):
                reasons.append('transport_loss:%d' % idx)
            last_trace.append(('QTX1', None))
        else:
            if re.search(r'(?:QT\d+|QTX\d+|CQ_CAPTURE_END)\b', line):
                reasons.append('marker_inside_line:%d' % idx)
            elif len(other) < MAX_LISTED:
                other.append(line[:200])
            rep['other_lines'] = rep.get('other_lines', 0) + 1
        last_trace = last_trace[-2:]
    rep['other_lines_sample'] = other
    rep['qt1_lines'] = len(qt1)
    rep['qtx_frames'] = qtx_seen
    if not lines or not lines[-1].startswith('QT1 ') or last_trace[-1:] != [('QT1', 'CNT')]:
        reasons.append('final_line_not_cnt')
    if (last_trace[:1] != [('QTX1', None)] or len(last_trace) < 2
            or len(lines) < 2 or not lines[-2].startswith('QTX1 ')):
        reasons.append('final_cnt_without_clean_qtx')
    if not reasons:
        rep['lines'] = qt1
    return rep


def analyze(raw, meta, cq=None):
    rep = extract(raw, meta)
    if rep['reasons'] or 'lines' not in rep:
        rep['verdict'] = 'INVALID'
        rep.pop('lines', None)
        return rep
    if cq is None:
        import cq  # noqa: F811  same directory
    rep['end_marker_from_verified_metadata'] = CQ_END
    result = cq.analyze_mcu([*rep.pop('lines'), CQ_END])
    rep['mcu'] = result
    rep['verdict'] = result.get('verdict')
    return rep


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--raw', required=True, type=Path)
    ap.add_argument('--meta', type=Path, help='default: RAW.meta.json')
    args = ap.parse_args(argv)
    meta_path = args.meta or Path(str(args.raw) + '.meta.json')
    try:
        if args.raw.stat().st_size > MAX_RAW_BYTES:
            raise ValueError('raw capture exceeds bounded input size')
        raw = args.raw.read_bytes()
        meta = json.loads(meta_path.read_text(encoding='utf-8'))
    except (OSError, ValueError) as exc:
        print(json.dumps({'verdict': 'INVALID', 'reasons': ['unreadable_input'],
                          'error': str(exc)}))
        return 2
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    rep = analyze(raw, meta)
    print(json.dumps(rep, indent=1, sort_keys=True, default=str))
    return 0 if rep.get('verdict') == 'PASS' else 2


if __name__ == '__main__':
    raise SystemExit(main())
