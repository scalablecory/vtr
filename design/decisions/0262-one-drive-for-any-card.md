# 0262: One drive for any card, and what a program does with it

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-26)
- Date: 2026-12-26
- Phase: 12m (batch 7)
- Governs: `hal/hyperv/`, `hal/linux/uring/`, `hal/nvme/`, `hal/sdhci/`, `hal/virtio/`,
  `hal/windows/ioring/`, `libraries/platform/usb/`, `libraries/storage/any-drive/`,
  `libraries/storage/block/`, `libraries/storage/drive/`, `libraries/storage/sd/`

## Context

Decision 0245 gave a program `append`, `keep` and `load` on a card, by the drive of one
file system. Its user is somebody whose program keeps files on a card that other people
bring (decision 0261: each layer knows its user). For such a program a good deal was left:

- a card is FAT or exFAT, and the program had to ask which, with an object of each;
- it could not wait until somebody puts a card in, nor say what is on it;
- directories, a file longer than the memory, and the free space were the volume's, with
  leases, cursors and errors of its own;
- each file had one date, unless the program set another before each call;
- a second coroutine that called the drive stopped the program;
- a step took 18 KB of coroutine frames with FAT and 22 KB with exFAT.

The phase and its aim are the owner's: "improving the APIs itself from the perspetive of a
shippable highly concise and understandable example" (2026-12-23). The list above and the
choices below are Claude's, and the PC lead accepted the design on 2026-12-26.

## Decision

1. **`vtr::any_drive` is a component of its own, over `fat::drive` and `exfat::drive`.**
   It has their calls, and looks at each which of the two is there. It is not an option of
   `drive`, because a program that knows its card would then link two file systems. It has
   no `volume()`: a program that wants the volume has chosen a file system.
2. **On a disk with a volume of each kind** the one with the `.ours` file is taken. When
   both have it, or neither, the drive refuses with `which_partition`, as decision 0245
   item 9 does for two of one kind.
3. **A new volume is of the kind that was there.** Without one it is FAT up to 2^35 bytes
   and exFAT above. That is where the SD Association changes from SDHC to SDXC, and where
   a PC's own dialog stops to offer FAT32.
4. **`changed(stop)` waits until a card is put in**, and tells each one once, the one that
   is there at the first call included. It is false after a stop. It takes no turn, so
   that a program can wait in one coroutine and write in another. It looks four times a
   second, only while somebody waits, and tells what two looks in a row have found. The
   device gives `medium_sign()`, which asks the medium nothing, and `timers()`. A device
   without them is refused by the compiler. Asking the card itself was not taken: it would
   need turns, wake a card that sleeps, and tell a card that is slow from one that has
   gone.
5. **A drive that is held open stays open over an exchange** between two calls: the next
   call lets go of the old mount without a write, and mounts the card that is there, with
   `changed()` or without. `.ours` is asked for again.
6. **The drive makes no mark of its own.** `.ours` stays, and names a file that the
   program writes anyway. A mark of the library's, such as `/vtr-drive.txt`, would be on
   every card of every program with this library, and each would repair the others' cards
   without a question. The reader of an example is told in two sentences what `.ours`
   does. A program closes the time in which a new card is a stranger's by
   `append(log, "")` when the card is put in.
7. **Calls take turns**, first come first served. The place in the row is in the waiting
   coroutine's frame, so there is no limit and no memory. Each call is whole; two calls
   are not. `turn(stop)` waits with a stop. `forget()` during a call is a mistake of the
   program, and panics.
8. **Dates come from a clock** that the drive is made with, anything with `unix_ms()`. A
   type argument carries it, so a drive without one has no code or byte of it. While the
   clock says a year before 1980, which no file can have, files keep the date they have.
9. **`list()` gives a list, not a cursor**: names, sizes and dates in pages of its own,
   good after the card has gone. A directory that is not there is an empty list; damaged
   entries are left out, and `is_whole()` says so. A list has a limit that the caller can
   raise. `read()` fills the caller's memory from a place in the file. `make_directory()`
   makes the ones above it too. `remove()` is false when nothing was there.
10. **Names are alike in every alphabet**, as on the systems that the card goes to. exFAT
    does so by the table on the volume, and `format` writes the specification's whole one.
    For FAT the table is `core`'s, chosen by a type argument: the drive has it unless told
    otherwise, a `fat::volume` has it when it asks.
11. **`free_bytes()` counts** the FAT, or the bitmap, once for a mount, because the count
    that a FAT32 volume keeps is wrong after a pull. It is late by what the first call
    reads.
12. **A device says that its medium stays**, `medium_stays`, or has `find_medium()`. A
    drive over one with neither does not compile. Before this a drive said "no card" of a
    card that nobody had looked for.
13. **A coroutine's answer is written in the caller's object** where a name is in it, and
    the coroutines that are awaited in several places are not inlined, so an operation's
    frames are one name and not five.
14. **Nothing that was read or marked before the medium was away is used afterwards.** The
    same card may have been at a PC, and an old sector written over the PC's costs its
    files. So an open drive compares the number of its medium at each call, and before
    each new try of a call. The number has `medium_sign()` and `medium_finds()` in it, how
    often the device has identified a card: a wire that is tied to ground gives one sign
    for all cards. After a failed request, nothing more reaches the device until the drive
    has looked, also from the user of `volume()` over an `sd::card`. No call returns with
    a sector unwritten. The price is a read of one block for each call on an open drive in
    a slot without the wire, and a flush more in a `keep()` over FAT.
    - **A call that has done nothing yet goes on** with the medium that is there, as a
      closed drive does, since nothing is lost. Only where going on would hide something
      does it throw `was_away`: in the middle of a call, whose work may be on the medium
      or not; after a use of `volume()`, whose user may have had something unwritten; and
      for a `read()` that is not at a file's beginning, or a program would put one file
      together from two. **`remove()` and `keep()` never go on by themselves with another
      card**: their name came from the card that was there, and on somebody else's the
      same name, `IMG_0001.JPG` for one, is another picture. `append()` and
      `make_directory()` destroy nothing, and go on. Of an exchange while the drive is
      closed nothing can be known: a program that removes what it has listed holds the
      drive open for both. The alternative, to throw at every exchange, made a program
      that holds its drive open fail for what the same program with a closed drive does
      not notice.
    - **A USB reader** tells of an exchange once, and only to the next command. After a
      reset it may have forgotten it, and a fault on the bus may take the answer. So
      `usb::msc::disk` ends the use of a removable medium for both (decision 0232).
    - `sd::card` says `closed` when no card is in it, and a USB host says it when its
      controller shut down with a buffer that it may still write to. The drive tells the
      two apart by the device's `ready()` before the request, and gives memory up only for
      the second. Another code in `sd::card` would have changed what its programs compare.
    - To go on by itself in the middle adds a line twice when the first try had reached
      the card. The code `changed` stays for a file that is shorter than it was on a card
      that never left.
15. **A volume beside one that cannot be read is not taken for the program's**, unless it
    has the `.ours` file or the name in `.partition`: else a damaged volume makes the
    program write to somebody else's, and `erase_and_format()` erase it. What could be
    meant is a partition of a type that FAT, exFAT or NTFS uses. Linux's own type is not
    counted, or a disk with a Linux system beside its data would always ask.
16. **A file that is marked read-only is not changed or removed**: cameras protect a
    picture so. The alternative, to clear the mark first, is what a person does who means
    it, through `volume()`.

## Consequences

- A call of `any_drive` on a closed drive reads two blocks more than one of `fat::drive`.
- A program that never calls `changed()` pays 12 bytes in a drive over a device that can
  tell, 16 over an `sd::card`, and 4 in an `sdhci` host, in an `sd::card` and in a
  `usb::stick`.
- A card that is exchanged in a USB reader is not told: the reader would have to be asked
  with a command. A drive that is held open finds it by the first request that fails, and
  what it reads from its memory until then is the old card's. A slot on a Raspberry Pi
  does not tell either, for its wire is not read.
- `basic_drive` has three members that only `any_drive` calls, and says so. The
  alternative was a common part below both, which would have moved every line of the
  search.

## Evidence

`any_drive_test`, and `drive_tree_test`, `drive_changed_test` over FAT and exFAT: each
call that writes with 720 to 1,760 power cuts, in two shapes of a torn sector, with no
older line, name or file lost. `any_drive_away_test` takes the simulated SD card to a PC
between two calls and at each command of one: the PC's files stay. `drive_step_test`
breaks each call off at each frame. The fuzz targets `any_drive_fuzz`, `drive_fuzz` and
`drive_exfat_fuzz` ran for 60 s each; the last one found a file whose damaged length made
a read endless.

Not shown: a real card, slot or stick.
