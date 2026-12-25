# text-grid tests

The evidence behind the Verification summary in `../README.md`.

- `text_grid_test`: layout and scale at each size class, refusals with their codes, glyph
  lookup of every font code point, UTF-8 decoding including Unicode's Table 3-8 example,
  log rows, newlines, wrapping, scrolling through a ring wrapped 250 times, the status
  line, U+FFFD substitution; a pass's rows bounded by `paint_pass_pixels` from 800 by 600
  to 3840 by 2160, the first paint's background in passes, and a paint in passes (a write
  between two) equal to a whole one.
- `text_grid_pixels_test`: storage of any contents blanked by the constructor, a status
  line marked after a log row painted too, mask validation and rounding, the palette
  distinct in 4:4:4 and wider, and painted framebuffers equal byte for byte to images a
  separate renderer in the test draws from the expected text, in RGB and BGR 8:8:8:8,
  5:6:5, packed 24-bit and 3:3:2, at scale 2, with stride padding untouched; painting
  independent of the framebuffer's old contents; dirty rows only.
- `text_grid_log_test`: a record's display line equal to the console's, its colours part by
  part, escaping, no row for a status (either sink), UTC and uptime times, the marked sink's approximate UTC equal to the
  marked console's, a record logged before a change of the wall clock drawn as logged (as
  the console printed it, marked or plain), the status attribute, and the paint task's
  first paint, status period, wake on a record, coalescing of a burst into one paint per
  interval, a scroll's repaint one pass per resumption, and its end.
- `text_grid_render_fuzz`: any bytes as text and operations, at scale 1 or 2 (a byte's bit
  chooses), with the framebuffer at exactly its span (ASan) and the stride padding checked
  after each paint.
- On QEMU: the UEFI platforms' display images (`display_1024x768_qemu`,
  `display_1280x800_qemu`, `a64_display_ramfb_qemu`) draw a known screen through
  `platform::display()` and compare the whole screendump, pixel for pixel, with
  `tools/test-runner/screen_text.py`'s rendering of the operations they log;
  `hello_web_qemu` does the same for `log_sink` with the event log's console lines
  (`screen_text.py --console`).
- Mutations: `mutations.json` (one, the paint task's waker taken back, survives: only a
  sanitizer sees a write to a freed frame).
