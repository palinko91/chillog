# Synthetic recordings tool

`tools/generate_synthetic_recordings.py` (standard library only) builds the
reproducible 2000 x ~1 MiB stress workload. It never touches the device,
never formats media and never overwrites files.

- Dry-run (default): prints required space + expected card percentage.
- Full run: `--execute` (requires free-space headroom, refuses collisions).
- Smoke: `--execute --count 3 --rows-per-file 20` (used by automated checks).
- Manifest: sizes, row counts, dates, SHA-256 per file.
- Cleanup: `--cleanup-from-manifest <manifest.json>` deletes only listed files.

See the script docstring for the exact full-run and powered-off copy
commands (`/mnt/card/chillog` only with the device powered OFF).
