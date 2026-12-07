# async-io

Status: not started (Phase 1).

The completion-oriented I/O contracts that backends implement and protocols consume:
operation lifecycle, buffer ownership across in-flight operations, cancellation, protection
against stale completions, and capability discovery. Stream, datagram, packet and block
interfaces are defined separately.

Contracts only. Contains no backend and no scheduler.
