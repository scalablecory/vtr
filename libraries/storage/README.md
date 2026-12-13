# storage

Block devices, partition tables, file systems and SD cards; each library's README cites
the decision records behind it. The `io::block_device` concept itself, and its contract suite, are in `async-io`
(`vtr/io/block.hpp`); the device drivers are in `hal/` (`virtio` blk, `nvme`, `sdhci`,
and `hal/linux/uring`'s files).

| Library | What it is for |
|---|---|
| [`block`](block/README.md) | The simulated block device (power loss and corruption injected) that the contract, the file systems and the crash tests run on; a window onto part of a device |
| [`partition`](partition/README.md) | GPT and MBR partition tables read from any block device |
| [`fat`](fat/README.md) | FAT12, FAT16 and FAT32 with long file names, read and write |
| [`exfat`](exfat/README.md) | exFAT, read and write |
| [`sd`](sd/README.md) | SD memory cards as block devices, over a host-controller concept |

## How they depend on each other

None depends on another: each is written over `io::block_device` (`async-io`), with
`core`, `buffer` and `coro`. A composition stacks them: a device from `hal/`, a window
from `block` over a `partition` entry, then `fat` or `exfat` on the window
(`examples/storage-demo` does this on an image).

## Shared conventions

- **Everything read from a medium is untrusted.** Partition tables, boot sectors,
  directories and allocation tables are checked before use and fuzzed (`fuzz/` in
  each library that parses one).
- **Crash behaviour is stated and tested.** A file system's README says what holds
  after a power loss (`exfat`'s list), and the tests cut power with `block`'s
  injection.
- **The operation owns the buffer**, as for every `async-io` device: a block read or
  write takes a lease.
- `fat` and `exfat` each have their own sector cache and value types today; a change to
  one is checked against the other.
