# 0295: Audio output is a hosted client presentation service

- Status: proposed
- Date: 2027-01-01
- Phase: 0
- Governs: `libraries/media/audio-output/`, `hal/linux/audio-linux/`,
  Windows audio backend at hal/windows/audio-windows/

The audio-output contract is a hosted presentation service for clients. Its callback
boundary accepts complete interleaved float frames at an exact requested rate and channel
count, with bounded variable callback spans. A backend owns its device queue and callback
thread; a client owns the callback context until stop returns. Stop prevents new callbacks,
waits for the callback already in flight, then drains or discards queued samples within the
device-wait timeout.

This does not settle a general no-OS audio I/O abstraction. The no-OS Momentum server has no
presentation or device stack, and this work claims no no-OS implementation. Linux ALSA and
Windows client backends are hosted components. No physical playback or listening evidence
is implied by endpoint or null-device tests.
