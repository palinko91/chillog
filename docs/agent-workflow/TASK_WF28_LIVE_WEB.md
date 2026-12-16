# TASK_WF28_LIVE_WEB — browser LIVE recording follow

Branch: `wf28-live-web-recording` from `wf27-final-audit-fixes@826be17`
(clean; WF27 acceptance preserved: 6.4-min recording demonstrated,
continuous 15-min test not performed; no RTC hardware; exFAT declined).
Skill: chillog-delivery (only). No flash/serial/format/deletion/cleanup/
battery/master work. Physical browser + radio test deferred to one
coordinated session with the user.

## Observable outcome

Opening the recordings page during a recording offers and follows LIVE;
history browsing never changes selection/chart; returning to LIVE catches
up; new sessions never mix; Stop hands over to the finalized file once;
zoom/pan pauses follow with a Resume action; 1 s in-flight-guarded polls
with visibility pause, bounded backoff and honest stale/disconnected
states; 500-point rolling window labeled as such; theme/units/humidity/
limits/legend/tooltips/export preserved; CSV/download/storage unchanged.

## Owning paths

- NEW `main/live_feed.{c,h}`: single bounded PSRAM rolling ring (500),
  seq, session gen/identity/start/end/complete/limits, own mutex.
  HTTP-safe (no LVGL/EEZ/FS inside, locks never cross sends).
- `main/chart_manager.{c,h}`: s_live_data refs route to the feed
  (single live buffer preserved, not duplicated); add TFT-side seq via
  existing append path.
- `main/recorder.{h,c}`: rec_done_t carries tap-captured limits;
  poll START-success begins the feed session, STOP ends it (final or
  temp identity + complete flag); sensor write-failure ends it as
  incomplete immediately.
- `main/ui/actions.cpp`: write-failure feed end (temp identity, current
  stamp, complete=false).
- `main/web_server.c`: GET `/api/live` (gen/since/meta cursor protocol,
  JSON nulls for invalid numbers, string escaping, Cache-Control:
  no-store, Host-gated, chunked send, route table + cap 20→21).
- `main/web/index.html`: LIVE option/status/poll engine/zoom-resume/
  handover (existing render pipeline reused, no CSV path changes).
- `main/web/test_web_routes.py`: `api_live` in the need-set.

## Non-goals

No live-push channel (polling only); no CSV/download/storage/partition/
GPIO changes; no TLSF work; temp-file `/api/list` entries untouched;
no new CSV format. Device browser/radio check waits for the user.

## Proof plan

- New `tests/host/live/` (real feed + stubs): lifecycle incl. failed
  Start/Stop and partial files, empty states, 600-sample rollover with
  continuous seq, cursor/gen/reset branches, concurrent append+read.
- `ui_interaction` harness `live_follow_tests`: real chart add/show/
  clear + real feed through Start→samples→history→Stop→new Start,
  rollover, threads; TFT freeze/mix preserved.
- New `test_live_api.py` (clock_api slice pattern): real handler +
  real feed; query validation, chunked JSON, nulls, escaping, no-store,
  authority, handover, 400s; no host-clock changes.
- `test_pages.js`-style `test_live_follow.js`: fixture DOM/fetch;
  delayed/out-of-order/duplicates, session change, reconnect, hidden
  tab, history selection, zoom/resume, unit/theme, handover, failed
  paths. Real-browser check only if available (label it).
- Full canonical suites, `validate.py`, `compatibility.py`, one
  guarded ESP-IDF 6.1 build (image identity, touched-file warnings,
  storage-safe flash args). Same-agent diff review, honestly labeled.

## Amendment (review corrections, same branch)

ChatGPT review of the published source reproduced three gaps, fixed as
corrections (implementation + evidence committed separately, same branch):

1. Initial LIVE view: first completed live poll auto-follows an active
   session; catalog-first and live-first boot orders converge via a
   live-aware catalog rebuild; deliberate history picks resolve boot and
   are never stolen. Proof: `testDiscoveryAndFollow`,
   `testLiveFirstCatalogLater`, `testUserPickDuringBoot`.
2. Stale async ownership: one view epoch across loadSelected/fetchUnit/
   enterLive/refreshList/handover; late responses dropped everywhere
   (chart/period/summary/unit/selection/controls/errors). Proof:
   `testHistoryToLiveStale`, `testHistoryAToBStale`,
   `testDelayedUnitStale`, `testHandoverInterrupted` (all fail pre-fix).
3. Feed mutex fail-safe: explicit creation only (boot reset +
   chart-locked ensure); acquisition verified before any shared access;
   zero-based HTTP snapshot. Proof: `test_live_feed_fail.c` with
   forced-NULL creation (fails pre-fix: begin reported an admitted
   session).

## Follow-up (same branch, user-requested, LIVE streaming user-accepted)

1. Correct Resume live visibility and meaning: Resume live means "return to
   following the newest samples after zoom/pan pauses following", never
   resume recording. Show only when an active LIVE view is paused; hidden
   during normal follow, history browsing, idle and after Stop. Hidden
   controls are absent visually AND from keyboard focus. Root cause found
   in source: `app.css` gives `button`/`.btn` `display:inline-flex` with
   no hidden-state rule, so `hidden=true` still paints. Fix: trailing
   `[hidden] { display: none !important; }` (beats author display rules
   and the media queries). Verified computed `display` in real Chromium,
   not just the `hidden` property in fixtures.
2. Stable LIVE/history layout: `#liveRow` reserves one 44 px touch-target
   height (Resume changes which controls occupy the row, never its height),
   badge/Resume fixed widths, status truncates on one line; `#liveScope`
   is a reserved text slot (no hidden-toggle) so LIVE/history switches
   never move the download controls or chart. Verified offsetTop-stable at
   desktop and 360 px phone widths across follow/paused/history-while-
   recording, badge compact, hidden Resume never in tab order.
3. Recording-limit lock policy: temperature/humidity enable + upper/lower
   (all six) are read-only while recording is active OR a Start/Stop
   command is pending; editable after Stop completes; edits apply to the
   next recording; blocked edits are never queued. Enforced in the six
   `main/ui/vars.c` setters (covers TFT editors, checkboxes, flows — no
   web limit API exists or is added). Lock driven at Start tap (snapshot
   is immutable in the queue; tap/snapshot/submit/lock all serialize on
   the UI task with no cross-task writers), released on failed Start,
   completed Stop, and sensor write-failure; never released during Stop.
   TFT: DISABLED editors/checkboxes with readable muted styling, lock
   hint line ("Stop recording to change limits." / idle "Changes apply to
   the next recording."), editor open-guard, Save re-check (a pre-Start
   draft refuses instead of applying later). Active session keeps its own
   CSV metadata, alert evaluation, TFT and web-feed limits (getters stay
   readable; Start tap-captured `rec_cmd_t` feeds the header/feed/overlay).

Proof: real-Chromium computed-visibility/focus/offset suite (stub server,
   no install) with limit-bearing fixtures both sides; new `limits-lock`
   device-state case through production vars/recorder/actions (all six
   mutations x idle/pending/active, failed-Start recovery, header capture
   of the next session); affected host suites + validate.py +
   compatibility.py; one guarded ESP-IDF 6.1 build. Flash + checks A/B
   wait for the user to finish the current recording (logging=0 gate,
   app-only flash, hash verify, no storage writes).
