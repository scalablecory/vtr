# canvas tests

The evidence behind the Verification summary in `../README.md`.

- `canvas_test` (`canvas_test.cpp`, `canvas_shapes_test.cpp`): every sRGB code through
  linear light and back unchanged, two codes against IEC 61966-2-1's two pieces, a mix at
  0, 255 and between (half of white over black is code 188, not 128), a coverage step at
  each end; the surface's refusals (memory short by one pixel, a zero side, a side past
  the largest); fills past every edge, at the 32-bit limits and under a clip, each on a
  surface framed by guard pixels that must stay untouched (`canvas_frame.hpp`); text
  pixels against the font's bits at scales 1 and 2, U+FFFD for an ill-formed byte, the
  ellipsis, text under a clip equal to the unclipped drawing inside it; presenting to BGR
  and RGB 8:8:8:8 and 5:6:5 with the stride's spare pixel untouched, an area clipped to a
  smaller framebuffer, an invalid view left alone. The shapes: a rounded corner's
  coverage pixel by pixel against the distance to the quarter circle (0, 51 and 246 of
  255), the four corners alike, the radius clamped, alpha; a ring's rim on its axis
  (whole in the stroke, half on each outline, none past it) in four directions; a
  quarter arc's sector, the rest untouched, its round ends half covered one pixel past
  each end; three quarters, an empty sweep, a sweep of 1.5 equal to the ring; the check
  and the cross inside their box; every shape past every edge and far outside, and under
  a clip.
- `canvas_zoned_test`: the layout's rows per zone by weight; a small surface and each
  invalid config drawing nothing; a boot's order (the lease live, two events, the claim
  live) counting both in flight; a line live at its zone's foot, its progress, its end and
  the served count; failed, cancelled and done lines; an event line and a category with no
  lane; a live line pinned at the foot under twelve newer ones and unpinned at its end;
  three live lines in a two-row zone (the newest keeps a row); forty operations in a zone
  of 32 slots counted in flight, their ends bringing the count back with no orphans; a
  ring's drop warning making the open line unknown and its later end ending it; the
  check's and the cross's colours in the framebuffer, and the framebuffer equal to the
  back buffer; a still screen painting nothing, a live line repainting its row alone, the
  waterfall's last frame once its bars leave the window; a frame copied to the screen once
  drawn whole, two rows redrawn side by side as one rectangle; a label past its bytes
  ending in an ellipsis before a character it would split, and its end still showing what
  it adds; a bar of no duration at the least width, and one ending at the window's right
  edge moved left to show whole; three operations of a lane in flight together in three
  sub-rows, a bar each, other lanes untouched; a finished bar's sub-row taken by a bar
  starting within its least width and free again later; a lane past its sub-rows with a
  "+N" badge, and none within them; a lane's track 14, 23 and 34 pixels high with 1, 2 and
  3 or more bars (10 rows of ink each), idle lanes 8 and the lanes inside their usual
  height, every lane busy at its usual height with a badge each, a lane's height stepping
  3 pixels a frame up and back, the lanes within the waterfall's height while a tall lane
  shrinks as every lane grows, an event's tick across the track taking no sub-row; zones
  side by side sharing their row at 1280 by 800 and stacked in it at 1024 by 768, and a
  first zone `beside` refused; an end repeating its start and a colon showing what
  follows; a status as a line's state; the status bar's text and counts; the paint task
  drawing a frame each interval while a line is live and sleeping until the status when
  nothing moves.
- `canvas_zoned_fuzz`: any sequence of starts, progress, ends, events, drop warnings and
  paints with texts cut from the input, on a 640 by 400 screen whose framebuffer has a
  spare pixel per line and a guard line: they stay untouched; then text at any place,
  scale and width.
- `zoned_display_runs`: the example's zones as it prints them.
- `canvas_zoned_screen` (`zoned_screen_test.py`): the example's last frame, written as a
  PPM, read back by `tools/test-runner/screen_text.py --zones` (the status bar, each
  lane's sub-rows of bars, each zone's rows with their marks and texts) and compared whole
  with `zoned_screen.txt`: the pixels show what the sink was told, and the reader the QEMU
  tests use reads them.
