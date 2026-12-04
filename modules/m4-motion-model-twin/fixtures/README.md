# M4 fixtures

M4 builds its test inputs when the tests run, from known values, so the right answer is always
known:

- Synthetic characterization dataset: generated from known model coefficients
  (`scripts/make_synthetic_dataset.py`); the fit must recover them (R4.5).
- Synthetic session file: generated from the plant model (`scripts/make_synthetic_session.py`);
  the ghost ball must equal the offline result (R4.9).
- Target shapes: checked against their closed-form formulas (R4.1).

The only stored input is the twin's sample session, `twin/public/sample_session.jsonl`, which the
stand-alone twin page opens with "Sample session".
