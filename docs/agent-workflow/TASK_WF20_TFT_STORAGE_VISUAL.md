# WF20: TFT Storage presentation repair

Status: visual implementation HOST-VERIFIED; target build/device acceptance
pending. This is a reissued package after the original temporary ZIP expired.
Review base: `513a963174d4f341b5443496d5c842f66ca3ec9c`.

Compact SD summary, 44 px separated actions, an opaque centered confirmation
and full-screen input shield. Exact warning and format controller API retained;
website, generated UI, SDK settings and storage/recording contracts untouched.

Host: 483 actual vendored LVGL sources compiled; full native visual/interaction
harness passes including missing-cache placeholders, both-theme storage states,
text bounds/contrast, pointer shield/Cancel/confirm, recording guards, screen
exit and 60 object/style/callback-stable cycles. These are software RGB565
renders with ESP/EEZ evaluation fixtures, not a physical TFT acceptance.

Separate format-controller findings are documented in the package REVIEW.md.
The real target branch with mocked services reproduces duplicate confirmation
consumption and an expired ARMED latch; SD reader/writer admission has source-
established gaps. The presentation patch does not fix or certify that backend.

No IDF build, flash, serial, card operation, push or merge here. Apply/reconcile
the patch and repair formatter findings separately before real-media formatting.
