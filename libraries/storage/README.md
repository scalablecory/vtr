# storage

Block devices, partition tables, file systems, SD and SDIO cards, raw flash; each
library's README cites the decision records behind it. The `io::block_device` concept
itself, and its contract suite, are in `async-io` (`vtr/io/block.hpp`); the device drivers
are in `hal/` (`virtio` blk, `nvme`, `sdhci`, and `hal/linux/uring`'s files).

| Library | What it is for |
|---|---|
| [`block`](block/README.md) | The simulated block device (power loss and corruption injected) that the contract, the file systems and the crash tests run on; a window onto part of a device |
| [`partition`](partition/README.md) | GPT and MBR partition tables read from any block device |
| [`fat`](fat/README.md) | FAT12, FAT16 and FAT32 with long file names, read and write |
| [`exfat`](exfat/README.md) | exFAT, read and write |
| [`sd`](sd/README.md) | SD memory cards as block devices, over a host-controller concept |
| [`sdio`](sdio/README.md) | SDIO cards, such as Wi-Fi chips: no storage, but on the same controllers as `sd`, whose requests it uses |
| [`flash`](flash/README.md) | Raw flash, erased before it is programmed: the device concept, its contract suite, and a device in memory with power cuts |
| [`spi-nor`](spi-nor/README.md) | Serial NOR flash parts as raw flash, over any SPI device; what the part is comes from its own SFDP table |
| [`kept`](kept/README.md) | One value of a program's, on a block device or in raw flash, that is whole after a power cut and never written over somebody else's data |
| [`drive`](drive/README.md) | A card, a stick or a disk with its volume, for a program that keeps files there: it finds, mounts and repairs by itself. Used as `fat::drive` or `exfat::drive` |
| [`any-drive`](any-drive/README.md) | The same for a program that takes what somebody puts in: `drive` over FAT or exFAT, whichever is there |

## How they depend on each other

Each of the block libraries is written over `io::block_device` (`async-io`), with `core`,
`buffer` and `coro`, and none depends on another but `drive` on `partition`, and `fat` and
`exfat` on `drive`, for one header each, `vtr/<name>/drive.hpp`. `drive` names no file
system, and `any-drive` is over both. `flash` is a contract of its own, since a flash
cannot be overwritten in place, and `spi-nor` is written to it. `kept` is written to both
contracts, and takes its memory from `allocators`. `sdio` uses `sd`'s requests and
controller concept, and `sync` and `executor` for its turns and limits; it is no block
device. A `fat::drive` stacks the others by itself. A composition that does it by hand
takes a device from `hal/`, a window from `block` over a `partition` entry, then `fat` or
`exfat` on the window (`examples/storage-demo` does this on an image).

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
