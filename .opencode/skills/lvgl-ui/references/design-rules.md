# Visual rules for the Chillog TFT

Use semantic names for background, surface, primary/secondary text, accent,
success, warning and error. Reuse shared styles instead of scattering colors.
Choose a restrained 4/8-pixel spacing scale that actually fits 480x272.
Make readings dominant, labels secondary and session/network state easy to find.

Use existing fonts and 2-3 meaningful sizes. Ensure body/secondary text has
readable contrast. Keep touch targets around44-48px where space allows; if a
smaller target is needed, justify it with measured touch usability. Never copy
an unconditional20px extended hit area from another panel: overlapping hit
regions and assumed parallax can cause the wrong action.

Keep pressed/disabled/active visually distinct and connect them to real state.
Use light state-change feedback; avoid permanent animation and expensive shadows.
A logging indicator must reflect actual recording state, not just a button press.

Inspect the longest filenames/messages, negative temperatures, humidity0/100,
C/F unit changes, Wi-Fi failures, empty history and full storage. Test the
smallest supported panel dimensions. State whether a screenshot is a native
render, simulator or illustrative mockup.
