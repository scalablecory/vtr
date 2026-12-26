# Changelog: ioring

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `block_file::medium_stays`: its medium cannot be taken out, so a `fat::drive` takes it
  without `find_medium()` (decision 0262).
  Usage guide unchanged: a program sees no difference.
- First version (decision 0212): a Windows I/O ring attached to an `iocp::port`, and files on
  it as block devices, cached or unbuffered, with flushes and durable writes.
- `ring::register_memory`: transfers whose buffers lie in registered memory use it.
- A usage guide (`USAGE.md`), with examples whose output is checked.
- Known hazards (README): A cached write is not durable;
  Unbuffered reads and writes of a file wait while that file is flushed;
  Cached transfers copy on the port's thread;
  Writing a part of a file that was never written holds the thread;
  A refused registration holds the thread.
