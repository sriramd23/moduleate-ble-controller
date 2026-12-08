# Synthetic protocol reference

Literal wire/state vectors and independent verification tooling for the
[protocol proposal](../../docs/protocol-v1.md). This is not a production parser,
transport, MCU firmware or hardware test. Full protocol acceptance remains open.

Run from the repository root:

```powershell
python tests/protocol/verify_vectors.py
python tests/protocol/reference/evaluate_state.py
```

These checks are distinct from ordinary unittest discovery. Generators under
`reference/` are authoring tools and must not be run to overwrite reviewed expected
vectors merely because a test fails. Future production implementations must remain
independent of the reference model. Historical batch verification scripts requiring
private archives are not part of this publication snapshot.
