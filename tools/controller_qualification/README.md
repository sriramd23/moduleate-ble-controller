# Qualification tools

`cq.py` analyzes MCU QT1 and Windows HQ1 records as separate clock domains.
`capture_mcu.py` and `cq_session.py` manage raw capture plus completion metadata.
`cq_lifecycle.py` and `cq_launch.ps1` track process lifetime/heartbeat and distinguish
completed from vanished recorders. `win_rawinput/` contains the Windows host recorder.

`cq_dummy_recorder.py` is a synthetic stand-in for lifecycle tests, never hardware
evidence. Offline unit tests do not open serial ports. Live MCU recording requires
pyserial and an explicitly reviewed device/session; it is not part of the quickstart.

```powershell
python tools/controller_qualification/cq.py --help
python -m unittest discover -s tests/controller_qualification
```

Analyzer exit 0 means analysis was written; inspect the report's verdict/integrity
fields. Missing completion metadata must not be reconstructed into a pass. Host
and MCU timestamps must not be subtracted to claim end-to-end latency.

The repaired recorder has software tests; its physical lifetime soak remains open.
See [progress](../../docs/progress.md) for invalid/incomplete historical captures.
