# Phase 20: APIs from their examples, storage, time and media

The part of [phase 12m](phase-12m-apis-from-examples.md) for storage, time, audio, signals
and pictures. 12m says how an item runs and when a component has reached its goal; it holds
here unchanged.

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason.

## Items

### Batch 7, storage (from phase 12m)

Decision 0245 (proposed) has the design for the frictions about a place that a program owns,
a card with its volume, and a file kept whole. Where it differs from a wish below, it says why.

- [ ] `kept` ([guide](../libraries/storage/kept/USAGE.md)): keep a log in flash or on a disk
      as easily as one value.
      Target example: examples/kept_log.cpp (new): the lift's log, with no checksum, padding
      or erase in sight.
      - [x] One value: `vtr::kept::value<T>(medium, {.name = "..."})` with `load`, `save` and
            `claim`, on blocks and in flash. Three broken saves in a row lose nothing, in a
            model of the cells (`kept_power_test`, `kept_search.py`).
      - `std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);`
        breaks 1: wanted `flash::simulated_chip chip({.units = 2});`.
      - "Many keys, a log" breaks 4: wanted `kept::log<entry> box(chip, {.name = "rides"});`.
      - [ ] The promise in flash rests on a model of half written cells. Cut the power of a real
            chip (a phase with hardware).
      - [x] A half written copy that the medium cannot read: `load()` gives the good one beside
            it, and `may_be_older()` is true when that can be an older value than the last
            finished save's (`kept_unreadable_test.cpp`, `kept_power_test`; decision 0245
            items 3 and 4). It took a new format on blocks, with a mark behind each copy.
      - [x] In flash a copy whose bytes went bad later, and can be read, makes
            `may_be_older()` true as well: its marks are looked for without its size. The sweep
            over power cuts has no false alarm (`kept_unreadable_test.cpp`, `kept_power_test`).
      - [ ] A copy whose marks went bad with it looks like a save that was cut, on both media:
            the older value comes with no word.
      - [x] The guides of `flash` and `block` teach no store of their own: `flash` compares
            writing over the settings with `kept`, `block` writes a system image that never
            starts by half (`block_image_test`).
      - [x] `kept_bench` is measured on a quiet machine (its README, "Benchmarks").
      - [ ] `kept` was run on the devices in memory and on a file on Linux only: not on a
            `spi-nor` chip's model, a card's, or a disk of QEMU's.
      - Holds 2: each failure is thrown, with a text that says what to do.
      - Holds 3: the same three calls on every block device and every flash device.
      - Holds 5: no example reaches inside the library or works around a defect of it.

- [ ] `drive` ([guide](../libraries/storage/drive/USAGE.md)): take the card that somebody
      puts in, with FAT or exFAT, by one object, and learn when another one comes.
      Target example: examples/drive_first.cpp (it is there): the washing room's coins on
      either kind of card. `any-drive` has the one for a card of a kind that nobody knows.
      - [x] `vtr::any_drive drive(card, clock, {.ours = log});` takes either kind (item
            `any-drive` below; decision 0262).
      - [x] `co_await drive.changed(stop)` waits until a card is put in, and tells each
            once (`drive_changed_test`). `sd::card`, `sd::high_speed_card` over `sdhci`,
            and `usb::stick` can tell; a device that cannot does not compile.
      - [x] `list("/logs")`, `read(path, at, memory)`, `make_directory` with its parents
            and `remove` (`drive_tree_test`, with 720 to 1,760 power cuts for each that
            writes).
      - [x] Dates of files from a clock, `free_bytes()`, and calls of several coroutines
            that take turns (`drive_tree_test`).
      - [x] A look-up's frames take 5.1 KB with Clang where they took 18.
      - [x] A drive over a block device that neither finds its medium (`find_medium()`)
            nor says that it stays (`medium_stays`) does not compile.
            `sd::high_speed_card` had lacked the first, and only a QEMU run showed it.
      - [x] A card that was at a PC while the drive was open keeps what the PC wrote
            (`any_drive_away_test`: at each command of a call, in slots with the wire,
            without it, and with one tied to ground), also from the user of `volume()`
            over an `sd::card`. Between two calls an exchange is no failure.
      - [x] `erase_and_format()` leaves other systems' partitions (`drive_guests_test`),
            and `erase_whole_disk()` is for who means all of it. A disk whose table is
            damaged, or whose beginning nobody knows, is refused with `may_hold_files`.
      - [x] `remove()` and `keep()` take no file of a card that was put in for the open
            one (`any_drive_away_test`); a card that is exchanged in a USB reader keeps
            its files also when the reader says only "reset" or its answer is lost
            (`any_drive_reader_test`).
      - [x] `erase_and_format()` takes a blank medium that it has looked at (up to 39 MiB),
            or one whose single partition for files holds a whole FAT, exFAT or NTFS volume
            with no other system's mark beside it, and refuses the rest (decision 0267;
            `drive_erase_test`, `drive_theirs_test`).
        - [ ] Data only between the places that are looked at is erased, and so is a system
              that is not in `foreign_marks.hpp` behind a volume that is still whole.
        - [ ] The places of md, LVM, ZFS, btrfs, LUKS, GEOM, DRBD and Apple's marks are from
              their documents and headers: no image of the real tools was tried (they are
              not on the PC).
        - [ ] A program that never erases grew by 864 bytes of code, 0.5 % (`drive_size_1`
              against main at 6fa764adf): most of it tells a first copy of a table that
              cannot be read from a damaged one, and notes the type of the partition.
        - [x] The 38.9 KB of symbols by which an image that erases with a drive had grown are
              gone: `kernel_guides_note_demo` has 42.0 KB less (sized symbols, 746,070 to
              704,054 bytes) and `kernel_guides_card_log_demo` 32.1 KB (390,127 to 358,055),
              both on qemu-aarch64-kernel. `storage_demo_uefi`, which calls only
              `fat::format()`, is as it was (431,391). The new rows of `drive`'s README and
              `drive_size_table` hold it. That is without `VTR_ASYNC_FRAMES`; with it
              `footprint.py diff` says 46.2 KB, 35.0 KB and nothing.
          - [x] A boot region's name is judged in the block that was read, without a copy:
                5.2 KB less on qemu-aarch64-kernel. On x86-64 the copy was 48 bytes of
                code.
          - [x] One coroutine reads for `is_whole_volume()`, `find_foreign_mark()` and
                `find_data()`, and plain code judges (`look.hpp`): 2.6 KB less, not the 6
                to 7 that were estimated. `begin_format()` reads for itself: its reads
                stand between writes.
          - [x] An erasing call links only the steps that it takes: 34.2 KB less in
                `kernel_guides_note_demo`, whose `erase_whole_disk()` never judged a disk
                and had all the code that does. `make_format()` in its caller was tried and
                dropped: 0.4 KB less, for 1.3 KB of frame held during the whole call.
          - [ ] A program with an `any_drive` still links all three ways of erasing, since
                `erase_with()` chooses at run time. No image has one.
          - [x] A disk that has another size after `look()` than before was exchanged, and
                the answer of `is_whole_volume()`, `find_foreign_mark()` and `find_data()` is
                `error::io`: nothing is known. A drive keeps one size for the whole look and
                was never affected. An exchange for a card of the same size only the device
                can tell.
          - [x] `is_whole_volume()` judges block 0 by `volume_in()` again when it is read a
                second time, so that another card's block with 0 reserved sectors, 0 FATs or
                no jump at its beginning is no whole FAT volume (`partition_format_test`).
          - [ ] `drive_exfat_fuzz` tried 4,553 inputs in 60 s, too few for its "clean" to
                mean much (`drive_fuzz` 18,989, `partition_fuzz` 483,333).
      - [x] `partition_to_erase()` and `erase_partition(shown)`: a person sees what would go,
            and just that goes (`examples/drive_erase.cpp`).
      - [x] A format that is cut at any byte of any write is known as begun, or the medium is
            as it was (decision 0267 items 7 and 8; `partition_format_test`,
            `drive_erase_test`).
        - [ ] An exFAT volume with a damaged second boot region, cut within the first write
              of its format, asks a person again. No reading can tell it: the first region is
              torn, the second was damaged before, and the sum over either is wrong. Only
              one more write, a sound second region before the mark, would, and it changes
              what a cut can leave. Asking is the safe answer meanwhile.
      - [ ] `open()`, `append()` and `keep()` mount an old FAT volume that holds together,
            also when another system uses the disk now: a file goes into clusters that the
            FAT calls free. Every system does so (the lead, 2026-12-26: it stays); the README
            names the hazard.
      - [x] A card detect that is tied to ground costs one call after an exchange, which
            writes nothing to the next card (decision 0267 item 12; `any_drive_away_test`).
      - [x] A name in every alphabet costs no search for each of its letters: a `load()`
            took 10 to 29 % more instructions than on 2026-12-25, a `keep()` 19 to 22 %,
            and now 4 to 6 % fewer and up to 1 % more (`drive_bench` with
            `tools/perf/insn.py`).
      - [x] `drive_bench`, with `free_bytes()` of 32 GB, and `any_drive_bench` are
            measured on a quiet machine (their READMEs, "Benchmarks").
      - [x] The 8 to 9 % that a `keep()` took longer than on 2026-12-25 were mostly the
            machine: the two binaries run in turn on a quiet one (8 rounds, pinned) differ by
            1 % on an open drive and 3 % on a closed one, and a `load()` is 5 % faster.
      - [x] A device with neither way to tell an exchange is refused by the compiler
            (`drive_unusable_*`).
      - [ ] `raspberry-pi`'s `card_slot` and the BCM2835's SDHOST cannot tell that a card
            came: the board's wire for it is not read, so `changed()` does not compile
            there.
      - [x] A card that cannot read a sector after a cut, two cuts in a row, a card with
            another life before, a clone: `drive_bad_days_test` lives such days at random
            and holds that nothing that was safe is lost without a word. A volume that
            writes never reads from a copy, and one that reads from a copy never writes.
        - [x] A card without the first block of its exFAT or FAT32 volume is read by the
              copy (`open_from_copies()`) and never written: `repair_from_copies()`
              refuses it, since nothing on a disk proves whose it is by now (decision 0245
              item 20; `drive_copies_test`). The person copies the files off and formats.
              The list marks what may be a deleted file, and gives the name that a cut
              `keep()` was for; `any_drive` says when the other volume may have the
              program's file too.
        - The three open items that follow are not planned: this is not a recovery tool
          (the lead, 2026-12-28, after the owner's "the purpose of this repo is not SD
          card recovery").
        - [ ] No copy: the first block of FAT12 and FAT16, a sector of a directory or of a
              file, exFAT's only FAT, which holds the chain of its root. What was in it is
              lost, and is said. Also a sector of both FATs, or the first block and a
              sector of the first FAT together.
        - [ ] A disk of 4096-byte sectors under blocks of 512 loses eight blocks at a cut,
              and refuses to write a part of them: the table's second copy helps no more.
        - [ ] A card that was cut, or whose drive was held open when it met the lost
              sector, is marked as in use, and then the second FAT is held to the weaker
              rule of a cut: a sector of it that is older than one cut could pass.
        - [x] `free_bytes()` over a FAT sector that cannot be read counts by the second
              FAT after `mount_from_copies()`, and says `reads_copy` on another volume
              that is only read (`fat_lost_directory_test`).
        - [x] Without tail calls (GCC at `-O0`) the stack does not grow with a file's
              length: the loops of `fat` and `exfat` start a task only for a sector that
              is not in the cache (`fat_stack_test` and `exfat_stack_test` compare 90 and
              900 clusters).
      - `vtr::fat::drive fat(small_card, {.ours = coins});` breaks 1: the reader has to
        know why a drive wants a file's name. The old wish, a drive that makes a mark of
        its own, is closed without the change: a mark such as `/vtr-drive.txt` is one that
        every program with this library would take for its own, and then repair a
        stranger's card without a question. Without `.ours` a used card stays at
        `needs_repair` until a person answers; with it, no file has to be invented, for
        the log is the mark.
      - `co_await drive.remove(std::string(directory) + "/" + std::string(file.name));`
        breaks 1: wanted `co_await drive.remove(file.path());`.
      - Holds 2: each failure is thrown, with a text for the person at the machine.
      - Holds 3: the same calls on every block device, over FAT, exFAT or either.
      - Holds 4: what a program with files on a card does is one call each.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `any-drive` ([guide](../libraries/storage/any-drive/USAGE.md)): keep files on
      whatever card somebody puts in, FAT or exFAT, by one object, and learn when another
      one comes. Target example: examples/drive_any.cpp (it is there): the orchard gate's
      log, and the people who change its cards.
      - [x] `vtr::any_drive` has the calls of `drive` and looks at each which of the two
            is there; a new volume is FAT up to 32 GB and exFAT above (`any_drive_test`).
      - `co_await drive.append(log, ""); // makes the file, and so the card ours` breaks
        1: the reader has to know why. A mark by the drive itself: see `drive`.
      - "Telling a card that is exchanged in a USB reader" breaks 4: wanted that `changed`
        asks the reader (TEST UNIT READY, and its unit attention).
      - Holds 2: each failure is thrown, with a text for the person at the machine.
      - Holds 3: the same calls on every block device.
      - Holds 5: no example reaches inside the library or works around a defect of it.
      - [x] A program that only reads links no code that writes (`drive_reads_footprint`).
            `kernel_guides_note_demo` holds three copies of a drive, a type of device each,
            and each had grown by about 15 KB (the search beside a damaged partition, the
            exchange of a card, the repairs). One copy only asks `holds()`.
      - [ ] A program with two types of device has nearly all of a drive's code twice:
            342.0 KB of code where one type has 191.7 (a `fat::drive` that calls `append()`,
            Clang 20 at `-O2`, a probe of 2026-12-26). The linker's `--icf=all` takes only 11
            of it. One device type in front of both (a virtual call and a coroutine frame for
            each request) makes it 196.0 KB, and costs a program that does not use it nothing.
            Proposed for `block`, as a class that a program names itself. The probe's has
            only reads, writes and flushes: what tells that a card was exchanged
            (`find_medium`, `medium_sign`, the counts of media) has to go through it too, or
            a drive would write to the wrong card. `kernel_guides_note_demo` would be its
            first user.
      - [ ] One type for "the medium I knew", which the drive and both file systems keep
            each in its own way.
      - [x] No other loop on `done()` has the fault of `exec::run` (Clang's elided frame with
            tail calls; `bug-reports/clang/002-elided-frame-tail-call/`): of 727 sources with
            coroutines, built by Clang 20 at `-O2`, 54 have an elided frame, and the tail
            calls left beside one touch no frame. The look was at the code after all
            inlining, and at no program outside the tree.

- [x] `block` ([guide](../libraries/storage/block/USAGE.md)): graded shippable (2026-12-27):
      a program tried against a power cut at each of its writes in three lines, and blocks
      written in one. Target example: `examples/block_first.cpp`, the system image, written
      through every cut of a run, with no buffer, lease, loop or count of writes.
      - [x] `block::write(disk, block, bytes)`, `read` and `flush` on any
            `io::block_device`, not members: the disk gets a copy in pages, never the
            caller's bytes, so a task can be destroyed. The price is in the guide.
      - [x] `block::simulated_disk disk({.blocks = 8})`, whose queue and log grow.
      - [x] A failure of the one-line calls is thrown, a full queue too, so there is no
            result to drop. The lease calls still return one.
      - [x] The loop that runs the disk is `vtr::exec::run(task, disk)`.
      - [x] `block::at_every_cut(before, write, look)` counts the writes, and `ok()` is false
            when there were none. A task that waits for something else panics.
      - [x] `block::slice_of(file, first, count)` throws.
      - [x] A place on a disk that knows its owner by name is `vtr::kept`'s.
      - [x] A time for each request was not built (the lead agreed, 2026-12-27): nobody in
            the tree waits for one, a made-up time says nothing of a real disk, and the
            guide sends the reader to the real one.
      - [x] The disk in memory keeps no more than the contract: a flush covers completed
            writes, a failed flush loses some of what it covered
            (`memory_options::failed_flush_loses`), and a cut tears the write on its way also
            without a write cache (`block_power_test`).
      - Holds 3: the disk under the code can be a file, a card or a drive.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `partition` ([guide](../libraries/storage/partition/USAGE.md)): find a partition by
      its name and open it in one line each, and make a card's table on the card. Target
      example: `examples/partition_first.cpp` with `door.hpp`: the device's settings
      partition, found, opened and made, with no buffer or wrapper. Decision 0272.
      - [x] `partition::describe(error)` has a text for each error, by the shared item on
            errors; the guide's list uses it in place of a function of its own.
      - [x] `partition::identify(disk, buffer)` has another answer for a blank disk, a file
            system without a table, a GPT without its mark and an MBR without partitions
            (decision 0245 item 11). It took the guide's list from one answer to these.
      - [x] `partition::read_table(disk)` and `identify(disk)` take any disk, with no
            buffer and no wrapper; a disk that throws is read by its second copy too. The
            forms with a buffer stay for `drive` and the images, which answer with codes
            until 13j's E9.
      - [x] `table.find("settings")`, `part.on(disk)`, `part.name_text()` and
            `part.type_name()`; `partition::open(disk, "settings")` is the first two with
            the refusals that a program needs that writes there.
      - [x] `partition::make_table(disk, parts, chance, prepare)` in place of a
            `write_gpt`: it writes on a blank disk only, does nothing where just this
            table is, and the same call finishes after a power cut. `erase_whole_disk` is
            a person's word.
      - [x] `partition::repair(disk)` writes a damaged copy anew from the sound one.
      - [ ] `make_table` and `repair` heal a first sector of 4096 bytes that cannot be read
            also on a drive with blocks of 512 that refuses to write a part of it: they
            write blocks 2 to 7 before block 0. `simulated_disk` takes such a write, so
            nothing shows it; it wants an option of `torn_blocks_fail` first.
      - `.unique = guid::parse("7D3B0A5C-6E61-4C0B-9A51-0F6E2B7C1D01"),` breaks 1: wanted
        `build_gpt(image, 512, chance, parts)`.
      - "Changing a table that is there" breaks 4: wanted
        `partition::add(card, {.name = "photos"})`, where there is room.
      - [x] Two sound copies of a GPT with other partitions are reported:
            `table::copies_differ`.
      - [x] `build_mbr` over a FAT or exFAT volume clears its boot sector: the table and the
            volume were both found (`whose_disk_test`).
      - [x] `table::primary` and `table::backup` say whether a copy is sound, damaged,
            unreadable or of another disk, so a program offers no repair for a failed read.
      - [x] `build_gpt` refuses a partition past the end of the disk, two that overlap and a
            type of zeros, with nothing written.
      - [x] `build_mbr` refuses a fifth entry, and each that the reader would refuse or not
            see, with nothing written.
      - [x] Each dropped partition is compared with the kept ones, so what is given overlaps
            nothing. Two dropped ones are not compared: that would take memory for all, and
            nobody is given them (the header and the README say so).
      - Holds 2: each error and each state of a copy has a text, and what makes a table
        refuses with nothing written.
      - Holds 3: how many partitions are kept is the program's to say.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `sd` ([guide](../libraries/storage/sd/USAGE.md)): use the card in a slot, and see it come
      and go, without knowing what a controller wants.
      Target example: examples/sd_log.cpp: the weather station, which writes to whatever
      card is in the slot, with one kind of error.
      - [x] A program that writes now and then needs no wait for a card and no memory of the
            last one: a `fat::drive` looks at the card in each call (`find_medium()`, which
            is `init()`).
      - `if (const auto found = co_await card.init({}); !found) {` breaks 2: wanted
        `co_await card.init();`, which throws.
      - [x] A card's block is read into any memory, in one line: `block::read(card, 0, bytes)`,
            where a program needed a type with `alignas(4)` before.
      - [x] `sd::card` in its usual form is under a file system, and the partition is found by
            the drive.
      - [x] A drive waits for a card: `drive.changed()`, over `card.medium_sign()`.
      - `if (!card.ready()) { // what the program remembers is of a card that is gone`
        breaks 4: wanted `co_await card.changed()` without a drive too. `exchanged()`
        alone misleads: it is true only from the second failure on, also for the same card
        when it could not be read just then, and false again after an `init` that failed.
      - `struct never_idle {` breaks 4: wanted one in the library.
      - "SPI mode, card removal events" breaks 4: wanted both.
      - "UHS modes (1.8 V signalling, tuning)" breaks 4: wanted 1.8 V where the board has it.
      - [x] A locked card is `read_only` where the slot's owner says that it has the wire:
            `sd::obeys_lock`, over `sdhci::host::write_protected()`. The SDHOST controller
            has no register for it.
      - Holds 1: a block is one call with its number and any memory.
      - Holds 3: the controller is the program's to choose.
      - Holds 5: no example reaches inside the library or works around a defect of its code.
- [ ] `sdio` ([guide](../libraries/storage/sdio/USAGE.md)): write the driver of a radio chip
      with its registers and frames, and leave the starting anew to the library.
      Target example: examples/sdio_target.cpp (new): the frames of the guide, with no lease,
      no dropped result and no loop around `start`.
      - `(void)co_await bus.start(); // could only say "canceled", and nobody can cancel here`
        breaks 1: wanted `co_await bus.start();`.
      - `const vtr::exec::executor::deadline until(loop, wait.source(),` breaks 4: wanted
        `co_await bus.wait_interrupt(mask, 1s, stop)`.
      - `(void)co_await radio.read(frames_at, sdio::addressing::fixed, 2, vtr::lease::borrow(head));`
        breaks 1: wanted `co_await radio.read<std::uint16_t>(frames_at)`.
      - `vtr::task<void> receive(vtr::exec::executor& loop, bus_type& bus, Take take,` breaks
        4: wanted `sdio::keep_running(bus, receive_once)`.
      - `struct never_idle {` breaks 4: wanted one in the library.
      - "It is not a driver of any function" breaks 4: wanted a driver for the Raspberry Pi's
        Wi-Fi chip.
      - "high speed (50 MHz)" breaks 4: wanted the faster modes.
      - [ ] The simulated card is kinder than a real one with a lost answer to a read: it
            sends no data then, so its queue keeps the frame. A real card may have sent it.
            `damage_block` shows the worse case: a frame of 1799 bytes that never was, out of
            two real ones (tried).
      - [x] A token that has already stopped ends every operation with nothing sent, also
            when the bus is free.
      - Holds 2: a failure is thrown, and its text tells a card that is gone, one that did not
        answer in time and one that refused apart.
      - Holds 3: how a chip's frames look is the program's to say.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `flash` ([guide](../libraries/storage/flash/USAGE.md)): keep a log in raw flash through
      any power cut, beside the settings, in one line.
      Target example: examples/flash_target.cpp (new): the thermostat's settings and the
      lift's log on one chip, with no checksum, padding or erase in sight.
      - [x] Settings are `vtr::kept`'s: the guide has no store of its own any more.
      - `class black_box {` breaks 4: wanted `kept::log<entry> box(flash, {.name = "rides"});`.
      - `vtr::task<void> create() {` breaks 4: wanted that `kept::log` owns its erase
        units, by a name, as `kept::value` does. The log takes the whole chip today.
      - `std::vector<std::byte> memory(step());` breaks 1: wanted
        `co_await flash.program(place, next)`, which pads.
      - `vtr::lease bytes = vtr::lease::borrow(memory);` breaks 1: wanted the same line.
      - `written.status.value();` breaks 2: wanted a result that the compiler does
        not let a program drop. A request without memory stays a value (decision 0124).
      - `std::vector<vtr::flash::unit_state> states(cells.size(), vtr::flash::unit_state::erased);`
        breaks 1: wanted `flash::simulated_chip chip({.units = 2});`.
      - `break; // it has no step of this number` breaks 4: wanted
        `flash::at_every_cut(save, look)`.
      - "A filesystem, wear levelling" breaks 4: wanted a store that spreads the erases.
      - [x] `memory_device` draws the value of a half written cell anew at each reading, which
            is the easiest case for a store that reads several times. Wanted: cells that keep
            their value until the next start (`unspecified_reads::settle_at_start`).
      - [x] A store that holds with such cells: `kept`, by decision 0245 item 3. The settings
            that the guide had before lost 126 of 4800 double cuts there.
      - Holds 3: the chip, its units and the places on it are the program's to choose.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `spi-nor` ([guide](../libraries/storage/spi-nor/USAGE.md)): write an image to a flash
      chip and check it, on any board with a bus.
      Target example: examples/spi_nor_target.cpp (new): the board's new program, written and
      checked, with no buffer pool and one kind of error.
      - `vtr::paged_buffer_pool<> buffers{vtr::spi_nor::whole_page_buffer};` breaks 1: wanted
        `spi_nor::device chip(loop, line);`.
      - `const auto opened = co_await chip.open();` breaks 2: wanted `co_await chip.open();`,
        which throws.
      - `inline const char* maker(std::uint8_t code) {` breaks 4: wanted `chip.id().maker()`.
      - `vtr::task<outcome> put(Flash& flash, std::uint64_t offset, std::span<const std::byte> image) {`
        breaks 4: wanted `co_await flash::write_checked(chip, offset, image)`.
      - `struct never_idle {` breaks 4: wanted one in the library.
      - "Two and four data lines" breaks 4: wanted a bus and a driver that use them.
      - "changing the protection" breaks 4: wanted `co_await chip.unprotect()`.
      - [x] An operation that an `open` cuts in two ends with `state_conflict` (`closed`),
            also when the new `open` has succeeded by then, and sends nothing to a wrong
            place (`spi_nor_reopen_test`).
      - [ ] A chip over 16 MiB without commands for four address bytes is left in that mode by
            `open` alone, so the board cannot start from it until it was without power.
            Wanted: a way to leave the mode, and the board's reset wired to it.
      - [x] Bit 5 of the status register alone is no protection on the W25Q128JV, by its data
            sheet; `protection()` gives the bits.
      - [ ] Other parts where bit 5 says "the other end" are still read-only with it, until
            the program leaves the bit out of `protection_bits`: no other sheet was read.
      - Holds 3: the bus, the board and the place on the chip are the program's to choose.
      - Holds 5: no example reaches inside the library or works around a defect of it.
- [ ] `fat` ([guide](../libraries/storage/fat/USAGE.md)): write a text at the end of a
      file, or replace a file safely, in one line each, on a volume that needs nothing but
      its card. Target example: examples/fat_station.cpp (it is there): the station's log
      and its settings on a card, dated, repaired after a power cut, with no buffer, lease
      or error switch.
      - [x] `fat::drive` (library `drive`, decision 0245 items 7 to 18): `append`, `keep` and
            `load`, which find, mount and repair the card by themselves, and say what stands
            on a disk without FAT. A power cut leaves the old file or the new one, and no
            line of an earlier call missing (`drive_files_test`).
      - [ ] A drive has one of FAT's hazards still: on a card that tears a sector, the size of
            the file that an `append` is changing can come out too small, and the lines of
            earlier calls go with the repair. `last_repair()` counts it.
      - [x] No cut leaves an empty file under a short name (`STATIO~1.NEW`): `keep` makes the
            file beside by `volume.create(path)`, whose entry is whole before it counts, for
            one flush more (`fat_rename_test`, `drive_files_test`).
      - [ ] `open()` with `.create` can still leave one: 3 of 800 cuts.
      - [x] A drive runs on a card of QEMU's (`sdhci-pci`, aarch64 `virt`), over FAT and
            over exFAT: 220 boots each, ended by killing QEMU at a random moment of
            `append` and `keep` in turn, and each next boot found every line and setting
            of a call that had returned. The kill loses no write that QEMU had answered,
            so it is weaker than `drive_files_test`'s cuts. It found that
            `sd::high_speed_card` had no `find_medium()`, so a drive never looked for that
            card (`sd_volume_test`). No image keeps the trial.
      - `constexpr const char* mark = "/cellar-log.id";` breaks 1: a log of many files
        needs a file by which the drive knows its card. That the drive makes one itself is
        closed without the change (item `drive`).
      - `vtr::lease bytes = vtr::lease::borrow(std::as_writable_bytes(std::span(line)));`
        breaks 1: wanted `co_await volume.write(file, file.size, line);`.
      - `std::vector<std::byte> sectors(8 * 512); // the volume keeps the sectors it works on here`
        breaks 1: wanted `fat::volume volume(card);`.
      - `using card_type = vtr::block::legacy::memory_device<>;` breaks 1: wanted
        `vtr::block::memory_device`; it goes with 13j's E9.
      - `(co_await volume.mkdir("/2026")).value();` breaks 2: wanted a thrown
        `vtr::failure` that says `no space` by itself (E9 as well; the text is there,
        `fat::describe`).
      - `while (const auto entry = co_await volume.next(place))` breaks 2: wanted an empty
        `std::optional` at the end.
      - [x] The volume of an ordinary card is found by the drive: `find_volume` with its three
            objects is gone from the guide.
      - [x] A card without FAT says what stands on it (`drive::error`).
      - [x] The loop, the mount and the repair after a failed save are in the drive's
            `append` and `keep`.
      - [x] A volume lets go of a card that was pulled out: `volume.abandon()`.
      - [x] A volume that needs a repair gets it when the program's own file is on it
            (`.ours`), and else when a person says so (`repair()`).
      - [x] Settings are kept whole by `drive.keep`, without two files that take turns.
      - [x] `volume.rename(from, to)`: a power cut leaves one name or both, never neither
            (`fat_rename_test`; decision 0245 item 16). A directory keeps its place.
      - "timestamps from a clock" breaks 4: wanted `fat::volume volume(card, clock);`. A
        drive has it.
      - [x] Names are compared in every alphabet, as other systems do, for a volume that
            asks for it: `volume<D, sectors, all_letters>` (`fat_names_test`; decision
            0262).
      - [x] An operation's frames take 4 KB at most with Clang, where they took 18
            (`tests/frames.json`).
      - [x] `volume.free_bytes()`, counted once for a mount (`fat_space_test`).
      - "coroutine frames come from the default pool" breaks 3: wanted
        `co_await volume.open(std::allocator_arg, frames, path)`.
      - Holds 5: no example reaches inside the library or works around a defect of its code.
- [ ] `fat` keeps synced data when a power cut tears a directory sector, where its caller
      asks for it (`repair_options`); the plain `repair()` does not. The programs and
      numbers are in `research/fat-torn-sector/` and `libraries/storage/fat/tests/README.md`.
      - [x] A log whose size was torn (`lost`): `repair_report::tails` and `tail_bytes` count
            the files whose chain was longer than their size, a `repair_note` names each,
            and `keep_tails` keeps the bytes. An append that was never synced leaves the
            same trace, and nothing on the volume tells the two apart.
      - [x] A new file in a deleted one's slot (`blocked`): the slot's old claim is cleared
            in a write and flush of its own, only when it has one, whoever deleted the file.
      - [x] A first cluster that is itself mixed (`mixed`): `shared_clusters::copy` settles
            every case of the sweep with all older files intact.
      - [x] A cut during `format` leaves nothing that mounts and is not clean.
      - [x] The README's guarantees 3, 5 and 8 say what holds and what an option has to ask
            for.
      - [x] `mixed` no longer happens under this library: a cluster's number reaches the
            device while its entry claims nothing (size 0, or deleted), for a write and a
            flush more at the first bytes of a file, a new directory and a truncation to 0,
            none for an append. 0 of 5000 cuts cross-linked or refused in each of ten
            sweeps, which gave up to 68 before.
      - [x] Entries behind a directory's end mark, left there by a cut that lost the sector
            before them, do not come back when new files move the end.
      - [ ] A repair of an entry damaged by something else than a power cut writes a new
            cluster and size in one write, so a second cut, during that repair, can still
            mix the number. Not seen in a sweep: found by reading `check_settle.hpp`.
      - [ ] A size torn so that it needs as many clusters as the chain has leaves no trace
            at all: the synced bytes past it are hidden and no report counts them.
      - [x] After `format` over an exFAT volume, whole or cut short, `exfat` finds no backup
            boot sector of the old volume (`fat_exfat_format_test`). With one FAT and a short
            root directory it mounted the old volume over the new one, after a whole format
            too.
      - [ ] A repair that copies counts only the clusters that are free before it: on a
            nearly full volume it fails with `no_space` though lost clusters would do.
      - [x] A `mount()` whose coroutine frame was refused can be called again.
      - [ ] An operation that a device error or a refused frame breaks off leaves clusters
            that no file has, or a chain longer than its file, until a `repair()`: of the
            single failed requests, 13 of 16 of a truncate to a longer size, 2 of 4 of a
            `remove`; of GCC's refused frames, 12 of 33 of a `mkdir`. No file loses bytes.
            The table is in `libraries/storage/fat/tests/README.md`, `fat_step_test`.
- [ ] `exfat` ([guide](../libraries/storage/exfat/USAGE.md)): append to a file, record
      through a power cut and replace a file safely, in one line each, on a volume that
      needs nothing but its card.
      Target example: examples/exfat_target.cpp (new): the camera's clips and the recorder's
      night on one card, dated, repaired after a power cut, with no buffer, lease, table of
      letters, record format or error switch.
      - [x] `exfat::drive`: `append`, `keep` and `load` as `fat::drive`'s, with the same tests.
            A cut that tears a directory sector hides the file until the repair that the next
            call makes, and the repair can leave bytes behind the last safe line that are not
            the file's (the `drive` README's hazard); `last_repair()` says so.
      - [x] A writable mount that asks for a repair has written nothing, also when the bitmap,
            the table of letters or the root is not allocated.
      - `std::vector<std::uint32_t> letters(exfat::upcase_room); // and which letters are alike here`
        breaks 1: wanted `exfat::volume volume(card);`.
      - `vtr::lease bytes = vtr::lease::borrow(piece);` breaks 1: wanted
        `co_await clip.append(second);`.
      - `using card_type = vtr::block::legacy::memory_device<>;` breaks 1: wanted
        `vtr::block::memory_device`; it goes with 13j's E9.
      - `(co_await volume.mount(card, sectors, letters)).value();` breaks 2: wanted a thrown
        `vtr::failure` that says `no space` by itself (E9 as well; the text is there,
        `exfat::describe`).
      - [x] A file is replaced whole by `drive.keep`, without the loop after a lost write, and
            a rename that was broken off is finished by the next call.
      - `if (!entry && entry.error() == exfat::error::not_found)` breaks 2: wanted an empty
        `std::optional` at the end.
      - [x] The volume on an ordinary card is found, and repaired when it is the program's, by
            the drive.
      - `struct record_head {` breaks 4: wanted
        `exfat::journal log(volume, "/Recordings/1.rec");`, which opens at the last whole
        record.
      - "timestamps from a clock" breaks 4: wanted `exfat::volume volume(card, clock);`. A
        drive has it.
      - "coroutine frames come from the default pool" breaks 3: wanted
        `co_await volume.open(std::allocator_arg, frames, path)`.
      - [x] An operation takes 6 KB of coroutine frames at most with Clang, where it took
            22: a lookup's name is no longer copied from frame to frame
            (`tests/frames.json`).
      - [x] `volume.free_bytes()` (`exfat_space_test`), and a volume that this library
            formats has the specification's whole table of letters.
      - [x] A file whose length needs more clusters than the volume has is `corrupt` where
            its zeros begin, not zeros without end (`exfat_check_test`; `drive_exfat_fuzz`
            found it as a hang).
      - [ ] A repair's bitmap is two bits for each cluster at once: by arithmetic 250 KB for
            a card of 128 GB with clusters of 128 KB, and 1 MB with clusters of 32 KB, which
            the card's format decides. Find out whether it can go over the volume in parts,
            in as many passes as the memory asks for.
      - Holds 5: no example reaches inside the library or works around a defect of its code.
- [ ] `exfat` keeps synced data when a power cut tears a directory sector. The numbers are in
      `libraries/storage/exfat/tests/README.md`.
      - [x] A set whose checksum alone is wrong comes back in `repair()`, with every synced
            byte and an end that is not sure; `repair_report::recovered` and a `repair_note`
            say so. A lookup before the repair fails with `corrupt`.
      - [x] The same for a directory whose set was updated in place.
      - [x] Sets behind a directory's end mark do not come back when new files move the end.
      - [x] A cut during `format` leaves nothing that mounts and is not clean.
      - [x] A file marked read-only is not written; `set_time()` holds over a mount and
            refuses a time that exFAT cannot write.
      - [ ] A length damaged otherwise than by a torn write can be too short, and a file
            without a chain then loses what lies past it in `repair()`; before, the whole
            file went. Nothing on the volume tells the two apart.
      - [x] `mount()` takes the backup boot region only while sector 0 has exFAT's name, as
            `fsck.exfat` does: not when another file system, a partition table or zeros
            stand there, over a card whose old backup in sector 12 is still sound.
      - [ ] `repair()` frees the clusters of a chain past its file's length without a note
            (`chains_cut` counts them); `fat` names them and can keep them.
      - [x] A repair's coroutine frames fit a board with 64 KB: 14 KB with Clang, which took
            58 (phase 12h, "The same cause in storage").
      - [x] A `rename`, or a directory's growth, that a device error or a refused frame
            breaks off leaves no file under two names on a volume that takes writes
            (`exfat_step_test`); a `mount()` broken off can be called again.
      - [ ] That cost an image that creates files 1,132 bytes of symbols
            (`kernel_xhci_storage_demo`, qemu-aarch64-kernel; `.text` +2,048, which grows in
            steps of 2 KB).
      - [ ] An operation broken off so leaves clusters that no file has, or a chain longer
            than its file, until a `repair()`: of the failed requests, 18 of 24 of an
            append, 9 of 12 of a truncate, 6 of 8 of a `remove`; of GCC's refused frames,
            72 of 108 of an append. No file loses bytes. One cause of the long chains:
            `release_tail` frees the clusters before it ends the chain. The table is in
            `libraries/storage/exfat/tests/README.md`, `exfat_step_test`.
      - [ ] A device that fails the first sync of a `rename` makes the volume ask for a
            repair also where the write itself failed and the new name never reached it.
- [ ] A type for volumes that are only read, `fat` and `exfat` alike (an image that reads
      its assets): today one mounted read-only pays for the write code's state (104 bytes
      more in `fat` since a file's first cluster is written in two steps), and a program
      learns only at run time that a write is refused. Wanted: a `volume` whose `write`,
      `mkdir` and `sync` do not exist.
- [x] `sd`'s card reports the lock switch: `geometry().read_only`, for a host that is an
      `sd::obeys_lock`.
- [x] `fat` and `exfat`: a `sync()` that succeeds after a failed one is true (decision
      0241): the volume writes again what it still has, and says `writes_lost` when it has
      not. Before, the file was gone after the second, good `sync()` and a power cut in 102
      of 640 runs (`fat`) and 72 of 448 (`exfat`). The dirty flag is on the disk while the
      volume takes writes (`fat_flush_test`, `exfat_flush_test`).
      - [ ] A volume does not hear of a flush that failed for another volume on the same
            device, unless the program calls `other_flush_failed()`. `partition::slice`
            could pass it on (decision 0241, item 9).
      - [x] A drive's `remove()` or `keep()` that had returned could be undone by a later
            cut, after one failed flush in it: its second try believed what the disk
            showed. `take_unsafe()` names what is in question, the drive keeps it, and its
            next call that writes sends it again (decision 0241, item 11;
            `drive_flush_test`).
      - [x] exFAT: one lost sector of the root directory put every file of the card out of
            reach, for `mount_from_copies()` too, as it was before (95 of 3,000 cuts).
            It passes over such a sector and says that names may be missing
            (`exfat_copies_test`).
      - [x] `fat`'s `mount_from_copies()` passes over a lost sector of a directory too,
            and says that names may be missing (`fat_lost_directory_test`).
      - [x] exFAT: with the FAT's first sector lost, which has the root's chain,
            `mount_from_copies()` gives the files of the root's first cluster and says
            that names may be missing (`exfat_lost_test`).
      - [x] exFAT: with sector 0 and a sector of the bitmap both lost, the files are read
            by `mount_from_copies()`, and no repair takes the disk (`exfat_lost_test`).
      - [x] The sentence of `io` names the calls that help when a sector is lost for good.
      - [ ] After a failed flush a device may show what it lost. A repair by another
            program, one that was started again meanwhile, or a program that keeps two
            copies in files, believes it: no cure is known (both guides, "When `sync`
            fails").
      - [x] Every call on a `fat::volume` or an `exfat::volume` that is not mounted says
            `invalid_argument` (`fat_unmounted_test`, `exfat_unmounted_test`).
- [x] Whose disk is it? `whose_disk_test` puts each writer (MBR, GPT, FAT with one and two
      copies, exFAT) over the finished disk of each other one and over a blank disk, whole
      and with a power cut at each write, and asks every reader: the new owner alone finds
      the disk, or after a cut at most one. It found an MBR over a FAT or exFAT volume.
      - [x] `sd` is tested with `exfat` and with an MBR and a GPT (`sd_table_test`).
- [x] `take_free_blocks`, which was copied in five cost examples, is one helper of
      `allocators`' testing headers (`free_blocks.hpp`): `block` does not depend on the pool.

### Batch 8, time (from phase 12m)

- [x] `nmea` ([guide](../libraries/time/nmea/USAGE.md)): `nmea::receiver` gives a position
      in degrees and a point in time, each in one call and with how good it is, from the
      bytes and the pulse (decision 0249); `decode<gga>(s)`, `degrees`, and decoders for
      VTG, GLL, GST and TXT. Examples: `nmea_where.cpp`, `nmea_clock.cpp`, `nmea_pulse.cpp`.
      - [x] A sentence that cannot be written, or decoded, says why in words.
      - Holds 3: the port, the length limit, a decoder of one's own and a machine without
        an operating system change a type or a line.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/nmea/framer.hpp framer_config`.
      - Held by the release check: `tests/fields_test.cpp`, `tests/framer_test.cpp`,
        `tests/pstm_writer_test.cpp`, `tests/sentences_test.cpp`.
- [x] `stability` ([guide](../libraries/time/stability/USAGE.md)): `steadiness` owns the
      past it looks back on, takes its sample interval as a time and offsets with holes,
      and gives each span a range that holds the truth 19 times in 20; `left_alone` does
      the same for a clock without its reference (decision 0249). Examples:
      `stability_first.cpp`, `stability_holdover.cpp`, `stability_known.cpp`.
      - [x] A `holdover` whose history is too small says `history_too_small`, and
        `reset` begins again.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/confidence_test.cpp`,
        `tests/total_edf_test.cpp`, `tests/windowed_test.cpp`.
- [x] `servo` ([guide](../libraries/time/servo/USAGE.md)): `clock_steering` and
      `controller`, a loop set up by names and units, that says for how long it is at its
      limit and what it refused; `knob` and `between_steps` (decision 0249). Examples:
      `steer.cpp`, `servo_valve.cpp`, `servo_knob.cpp`, `servo_between.cpp`.
      - [x] `knob.learn(code, rate)` keeps the slope through a month at one setting; the
        level follows the oscillator as it ages.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `oscillator` ([guide](../libraries/time/oscillator/USAGE.md)): `crystal` learns a
      crystal's rate over the temperature, says how sure a prediction is and whether that
      temperature was ever seen, and `compared_to` can be set alone; `steadiest<2>` chooses
      over a span in seconds, in 16 KB for each oscillator (decision 0249). Examples:
      `oscillator_first.cpp`, `oscillator_alone.cpp`, `oscillator_choose.cpp`,
      `oscillator_known.cpp`.
      - Holds 3: another crystal, thermometer, comparison, span and number of oscillators
        are an argument each.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/oscillator/model.hpp model_config`.
- [x] `timebase` ([guide](../libraries/time/timebase/USAGE.md)): a moment is printed as a
      date and a time of day, in UTC or at a fixed offset from it; and four units whose
      direction is a word (decision 0249). Examples: `timebase_first.cpp`, without a
      division, and `timebase_wall.cpp`, a timer's moment to the nanosecond.
      - [x] A time that cannot be converted says why in words.
      - Holds 3: another satellite system, counter width, rate or format is a name or a
        template argument.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `robust` ([guide](../libraries/time/robust/USAGE.md)): `outliers<31>` owns its
      window, takes a `double` and is told its limit in standard deviations; `creep` finds
      a small lasting change, says by how much and since when, and leaves a NaN out and
      counts it (decision 0249). Examples: `robust_first.cpp`, `robust_creep.cpp`,
      `robust_trouble.cpp`.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `estimation` ([guide](../libraries/time/estimation/USAGE.md)): a filter for a clock
      that takes times and errors, and leaves out what cannot be, with a way back.
      - [x] `clock_filter`, in units and without a matrix: it leaves out what cannot be,
        and finds a clock that somebody set with the eighth reading (decision 0249).
        Examples: `estimation_network.cpp`, `estimation_set.cpp`.
      - [ ] "Extended and unscented filters" breaks 4: wanted the extended filter. No
        program in the tree needs one; the first that does brings its test.
      - Holds 3: the number of states, the matrices, the noise and the gate are the
        caller's.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `clocksim` ([guide](../libraries/time/clocksim/USAGE.md)): oscillators by the name
      of their kind, each number with its source; `step(s(1), {.steered = rate})`; outages
      that come again; and `clocksim::bench`, a whole board whose receiver can fail
      (decision 0249). Examples: `clocksim_first.cpp`, `clocksim_board.cpp`.
      - [x] `gps.add_outage(hour * 3600, hour * 3600 + 60)` says whether it was kept, and
        the compiler insists on a look.
      - Holds 3: every noise, fault and receiver property is a field, and the program under
        test is the caller's own.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/hat_loop_test.cpp`, `tests/hat_test.cpp`.
- [x] `gpsdo` ([guide](../libraries/time/gpsdo/USAGE.md)): a quartz by the name of its
      kind, a loop that keeps its own steering, and errors that are not squared.
      Example: `libraries/time/gpsdo/examples/gpsdo_three.cpp`, the ensemble's time, the
      steered quartz's and the raw receiver's, each with how good it is.
      - [x] `gpsdo::clock` (decision 0249): the first program names what stands on three
        data sheets, the clock knows what the DAC did and the steps of its timer, and
        finds a lasting error by itself. `good_to` holds in 28 of 30 situations; the guide
        names the two others.
      - [x] `gpsdo::ensemble_clock` (decision 0249): several receivers and second clocks
        beside a `clock`, in the same words: `gpsdo::receiver{.jitter = ns(2.1)}`, two on
        one roof with `.under("roof")`, and no `q1` or square in a program. Each of its
        three times is within its `good_to` 97 times in 100 or more in ten situations.
      - [x] Two receivers that drift apart: the quartz names the right one, or `fault()` is
        `blame::either` and `good_to` has the parting in it (decision 0249, item 8).
      - [x] Why `gpsdo_bench`'s "discipline update" takes 102.1 ns on a Ryzen 9 5950X and
        1,352 ns on the i7-4810MQ (2026-12-16): `fmath::sqrt` was an integer root until
        2026-12-23. The sources of 2026-12-16 take 518 ns on the 5950X, and 114 ns with
        today's `fmath`; "ensemble update" 1,027 and 395 ns. No subnormal number is in it.
      - [x] `gpsdo_bench`'s "discipline update" closes its loop and checks that it keeps the
        lock. Before, its phase ramped and the loop went round lock, holdover and recovery.
        - [x] Its number from a quiet machine, in the README's table (2026-12-25).
      - [x] What a second costs a Cortex-M33 with its doubles in software, counted by QEMU
        (`cm_gpsdo_second`): 163,000 instructions for `gpsdo::clock` and 1,843,000 for an
        `ensemble_clock<3>`, 0.11% and 1.2% of 150 million. The integer roots are 28% and 7%
        of them. The RP2350's double-precision coprocessor is not used, and at this share
        it is not worth a library of its own.
      - [x] `ensemble_clock<3>` took 21 KiB of stack when its clock locked, and overflowed the
        16 KiB of a microcontroller. It takes 9.3 KiB.
      - [ ] "receiver time-jump detection from receiver messages" breaks 4: wanted
        `clock_reading::jumped`, once a receiver in the tree reports it.
      - Held by the release check: `vtr/gpsdo/capture.hpp converter_config`,
        `vtr/gpsdo/capture.hpp density_config`, `vtr/gpsdo/capture.hpp frequency_config`,
        `vtr/gpsdo/clock_ensemble.hpp member_config`,
        `vtr/gpsdo/clock_ensemble.hpp group_config`,
        `vtr/gpsdo/clock_ensemble.hpp clock_ensemble_config`,
        `vtr/gpsdo/compensation.hpp feedforward_config`,
        `vtr/gpsdo/compensation.hpp calibration_config`,
        `vtr/gpsdo/compensation.hpp dither_config`,
        `vtr/gpsdo/discipline.hpp discipline_config`,
        `vtr/gpsdo/ensemble.hpp ensemble_config`, `vtr/gpsdo/pps.hpp pps_config`,
        `tests/capture_test.cpp`, `tests/clock_ensemble_test.cpp`.
- [x] `hatproto` ([guide](../libraries/time/hatproto/USAGE.md), decision 0249): records
      that say what they are (`frame->as<hatproto::epoch>()`), times in units and how good
      they are (`second->good_to()`), `text_reader` for a Pi with only the serial line,
      and two programs for the Pi, `hatproto_watch` and `hatproto_say`.
      - [x] The board's firmware sends `$PVTRX` ("PPS was at your clock X"), within 1 ns of
        the simulator's own count over two hours, and does what `$PVTRC` asks with `BAUD`,
        `DELAY` and `OUTPUT`.
      - [ ] The firmware refuses `SAVE`, `SURVEY` and the two 10 MHz outputs, sends no
        `cross` record and no marker, and reads no `config` records:
        `platforms/rp2350-gpsdo-hat/README.md`, "Not supported".
      - [ ] `rp2350_board::release_rstidx()` takes index 0 to be one period after the
        timer's value at the release. Every coarse window needs it exact, and the timer is
        not known to a tick against the reference's edge. The twin gives it exactly, so
        only the board on the chip's register models (item F5), or a bench, can show it.

### Batches 11 and 12, audio, signals and pictures (from phase 12m)

Decision 0247 has the design for the eleven audio and signal components, a twelfth,
`audio`, on top of them, the two parts it is built in, and which of the wishes below it
does not follow. Not `color`, `theme` and `text-grid`.

- [x] Part one of 0247, items 1 to 13 (2026-12-24): units, files, named filters, effects and
      the chain.
- [x] Part two of 0247, items 14 to 20 (2026-12-24): loudness by BS.1770-6 and the peak
      between the samples, the player, `switcher`, `hold_back` and `contour::enhancer`.
      `contour_wav` keeps the lower calls; the record says why.
  - [ ] The EBU's test signals 7 and 8, and the recordings of ITU-R BS.2217, are not tried
        against `loudness`: they have to be fetched, and their licences looked at.
  - [ ] No loudness range (LRA, EBU Tech 3342).
- [x] First numbers of `audio_bench` and `audio_meter_bench`, on a quiet machine, in the
      READMEs of `audio` and `audio-meter` (2026-12-25), and those of `contour_bench`.

- [ ] `color` ([guide](../libraries/media/color/USAGE.md)): hex in and hex out, and a
      blend that names its space once. Target example: examples/color_target.cpp (new):
      the tints of a brand color with the contrast of each, in five lines from `"#c2185b"`
      to hex, with no pixel format and no hue set by hand.
      - `decode<b8g8r8x8, srgb>(one)` breaks 2: wanted `from_hex(one)` for a color kept as
        `0xrrggbb`. (Hex text and `0x1f78b5_srgb` came with 12g's (j6a), in `hex.hpp`.)
      - `white[2] = std::numeric_limits<float>::quiet_NaN();` breaks 5: wanted no line.
      - `mix(convert<oklch>(blue), convert<oklch>(yellow), t)` breaks 1: wanted
        `mix<oklch>(blue, yellow, t)`.
      - `shade[0] += step; // lightness` breaks 2: wanted a name for each coordinate.
      - "wants lookup tables for 8- and 10-bit inputs, which the library does not build
        yet" breaks 4: wanted a table that the library builds for a pixel format; a
        `gamut_map` takes about 20 us for a color that does not fit.
      - Holds 3: another space, white, number type or pixel format is another template
        argument or a struct of the user's own, and no call changes.
  - [ ] Defect: greys and white converted to Oklch come out with a chroma of 1e-8 to 4e-8
        and hue 89.88, not hue 0 as the README had it, so `mix` turns a tint of
        `color<srgb>{0.9f, 0.1f, 0.2f}` peach (`#f4a971` halfway to white) instead of pink
        (`#fd9e99` with the hue missing). A test of greys in every polar space would show
        it. CSS Color 4 treats a chroma this small as a missing hue.
- [ ] `theme` ([guide](../libraries/media/theme/USAGE.md)): a theme that costs a large
      program nothing to compile, and nothing to share. Target example:
      examples/theme_target.cpp (new): two files that share a theme, with no struct filled
      by hand.
      - `consteval app_colors pick(theme::mode now)` breaks 1: wanted `struct app_colors :
        theme::table<ground, text, accent, lane> {};`, filled by the library.
      - "Compiling a theme takes seconds" breaks 4: wanted under half a second. Most of it
        is Oklch arithmetic in `fmath`, step by step in the compiler's interpreter.
      - Holds 2: one object has both modes, and `colors[accent][now]` reads as what it is.
      - Holds 3: a color, a rule, a role, a set or a requirement of the program's own is one
        more call on the recipe. Holds 5: no example works around anything.
- [x] `wav` ([guide](../libraries/media/wav/USAGE.md)): graded shippable (2026-12-24): a
      sound to a file and back in one call, a recording of any length, a long file block by
      block, and all of it without files too (0247 item 6; the target program is
      `examples/wav_chime.cpp`).
      - [x] `load`, `save`, `open` and `create`; `input` and `output` over a source and a
            sink of the program's; `from_bytes` and `to_bytes`.
      - [x] The reader takes a length of 0xFFFFFFFF and a last pad byte that is missing.
      - [x] Its errors have a text each.
      - [ ] A recorder that was switched off can leave a header that says 0 bytes of
            sound, with all of it behind. `open` takes that for an empty file:
            `filter_hum` writes 0.0 seconds and ends with 0 (tried, 2026-12-26). Wanted:
            read to the end when the file's own size is 0 too, as with 0xFFFFFFFF, and an
            error or a flag when `data` says 0 and bytes follow.
      - The plan had a loop over the file's blocks; `each_block` is a call in its place,
        since a file that is cut off ends a loop as a whole one does.
      - Held by the release check: `tests/test.cpp`.
- [x] `audio-sample` ([guide](../libraries/media/audio-sample/USAGE.md)): graded shippable
      (2026-12-24): bytes cut anywhere, and the way down to fewer bits with dither (0247
      items 3, 4 and 7; the target program is `examples/sample_pipe.cpp`).
      - [x] `decoder`, `encode` with a `dither`, and `name(format)`.
      - [x] Its errors have a text each.
      - Held by the release check: `tests/test.cpp`.
- [x] `audio` ([guide](../libraries/media/audio/USAGE.md)): graded shippable (2026-12-24):
      effects by name, for a sound that plays or a whole recording (0247 items 1, 12, 13, 16
      to 19, 23 to 25 and 27; the target program is `examples/audio_fade.cpp`, a garden that
      fades from rain at one sample rate to birds at another).
      - [x] `loudness_of`, `true_peak_of`, `player` and `hold_back`.
      - [x] `limiter{.ceiling = -1_dB}`, which turns down only the peaks.
      - [x] `to_rate(48_kHz)`, and a `player` that takes sounds of any rate.
      - [ ] Echo and reverb want memory of the caller's in a chain (0247, "Not now").
      - [x] Its times in the README, from a quiet machine (`audio_bench`, 2026-12-25).
      - Held by the release check: `tests/audio_chain_test.cpp`.
- [ ] `audio-process` ([guide](../libraries/media/audio-process/USAGE.md)): a box with
      named knobs that turn while it plays. Target example: examples/process_target.cpp
      (new): the telephone in stereo, in one object that holds its memory, its strength
      turned during the song, and the fuzz as a function given to it.
      - [x] `workspace<Sections, Channels>` holds the memory (0247 item 19). As one object with
            knobs, the telephone is a chain of `audio`.
      - `if (!effect.bind(telephone, 1, memory, 1, 2.5)) // all of it, 2.5 times as loud`
        breaks 2: wanted `bind(telephone, {.channels = 1, .strength = 1, .gain = 2.5}, memory)`.
      - `bool aliases(const void*, std::size_t) const noexcept { return false; } // and borrows nothing`
        breaks 1: wanted a stage that is only `process`, or only a function.
      - `const double mix = 0.85, volume = 0.5; // 15 % of the guitar stays as it was`
        breaks 4: wanted `box.set_strength(0.5)`, which glides there.
      - Holds 3: filters, channels, block sizes and a stage of one's own each change one
        argument or type.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/test.cpp`.
- [ ] `audio-dynamics` ([guide](../libraries/media/audio-dynamics/USAGE.md)): a band that
      works as soon as it is made, on blocks. Target example: `examples/band_steady.cpp`: a
      booming note held with one object and one call for each block.
      - [x] `hold_back` in a chain of `audio`, on as soon as it is written, and
            `workspace<Channels, Groups>` for the band by itself (0247 item 19). `amount`
            keeps its default of 0: `contour_wav` relies on it.
      - [x] `config::bass_notes(73)` and `config::hiss()`, the same as `audio`'s
            `holding::bass_notes()` and `holding::hiss()`, whose `.notice` says how soon a
            note counts. The numbers are proposals, for ears to judge.
      - [x] `duck` in a chain of `audio`: `music.process(block, voice)`.
      - `band.reset(); // else each later frame is refused too` breaks 5: wanted the frame
        refused and the next one welcome.
      - Holds 2: a chain's band has a pitch, a level and a time with units, and the fields
        of `config` have their unit in the name.
      - Holds 4: detection in the band, linked channels, an onset kept, a controller for
        another sound, and its gain to look at.
      - Held by the release check: `tests/control.cpp`, `tests/test.cpp`.
- [x] `audio-meter` ([guide](../libraries/media/audio-meter/USAGE.md)): graded shippable
      (2026-12-24): blocks in, decibels out, and loudness as it is measured today (0247
      items 14 and 15; the target program is `examples/meter_match.cpp`).
      - [x] `loudness` by BS.1770-6, `true_peak`, and `meter<N>` with `rms_db()` and
            `peak_db()`.
      - [ ] A longer filter in `true_peak`, if it costs little: a reader with 400 samples
            finds up to 1.3 dB more in noise up to half of the rate.
      - [x] `audio_meter_loudness_test` takes 39.5 s on linux-aarch64 under emulation, where
            it took 115.7 (2026-12-25); the host presets run the full sweep.
      - [x] `loudness` at 96 kHz takes 809,200 instructions for 10 ms, where it took 3,030,310
            (2026-12-25): the standard's low-pass, several samples at a time and without the
            taps that are 0. The README says why that rate costs more.
      - [x] `true_peak` takes 599,110 instructions for 10 ms at 48 kHz, where it took
            1,917,768 (2026-12-25): its sums are made for several samples at a time.
      - [x] The times of `audio_meter_bench`, `signal_resample_bench` and `audio_bench` in the
            READMEs are from a quiet machine, after all of them got faster (2026-12-25).
      - Held by the release check: `tests/test.cpp`.
- [ ] `audio-transition` ([guide](../libraries/media/audio-transition/USAGE.md)): "play
      this now", as one call. Target example: `examples/change_many.cpp`: a player whose
      button is pressed at any time, the last press winning, with no class of the
      program's own.
      - [x] `switcher`, whose wish waits, and `shape::equal_power` (0247 item 18).
      - "A failed `process` is sticky until `reset`" breaks 5: wanted the sample silenced
        and counted, as in `audio`.
      - [x] The switcher works out from the filter how long it runs unheard, by
            `signal-filter`'s `time_constant`, as `audio`'s chain does.
      - Holds 1: two calls are all there is, `play` and `process`, and the memory is inside.
      - Holds 2: a strength, a gain, a fade and a shape are named fields.
      - Holds 4: a wish at any time, several filters, any effect of the program's own by way
        of `processor`, and fades for like and for unlike sounds.
      - Held by the release check: `tests/test.cpp`.
- [x] `gain-curve` ([guide](../libraries/media/gain-curve/USAGE.md)): graded shippable
      (2026-12-24): a level in, a factor out, silence included (0247 item 11; the target
      program is `examples/curve_voice.cpp`).
      - [x] `leveler`: `gain(level)`, with `.makeup_db` in its settings. A type of its own,
            since `audio-dynamics` keeps a `compression` for each band and has no use for a
            make-up gain.
      - Held by the release check: `tests/test.cpp`.
- [x] `signal-envelope` ([guide](../libraries/media/signal-envelope/USAGE.md)): graded
      shippable (2026-12-24): a follower that is given sound and asked how loud (0247 item
      10; the target program is `examples/envelope_needle.cpp`).
      - [x] `follower`: a sample or a block of several channels, `level_db()`, and a hold.
      - [x] `ahead`, the gain of a limiter as a part of its own (0247 item 26).
      - Held by the release check: `tests/test.cpp`.
- [x] `signal-resample` ([guide](../libraries/media/signal-resample/USAGE.md)): new, and graded
      shippable (2026-12-24): a signal at another sample rate, block by block (0247 items 21
      and 22; the target program is `examples/resample_card.cpp`).
      - [x] `resampler`: `process`, `end`, `needed` and `window_seconds`, all memory inside.
      - [x] Its times in the README, from a quiet machine (`signal_resample_bench`,
            2026-12-25).
      - [x] From 192,000 to 48,000 it takes 3,374,087 instructions for 10 ms, where it took
            5,037,270 (2026-12-25): a place that is a row of the table takes that row. Its new
            times wait with those of `audio-meter`.
      - [ ] A processor without a floating-point unit wants a shorter filter.
      - Held by the release check: `tests/signal_resample_test.cpp`.
- [x] `signal-filter` ([guide](../libraries/media/signal-filter/USAGE.md)): graded shippable
      (2026-12-24): a filter that keeps its own state (0247 item 9; the target program is
      `examples/filter_heart.cpp`).
      - [x] `chain<N>`: `clean(sample)`, and `change(sections)` while it runs.
      - Held by the release check: `tests/section_test.cpp`.
- [x] `filter-design` ([guide](../libraries/media/filter-design/USAGE.md)): graded shippable
      (2026-12-24): the filters that people ask for by name, and a look at what they do
      (0247 item 8; the target program is `examples/design_equalizer.cpp`).
      - [x] The filters by name with named fields, `butterworth_low_pass<4>` and its like,
            `bilinear` told the pitch to keep, and `response_db`.
      - Held by the release check: `tests/test.cpp`.
- [ ] `contour` ([guide](../libraries/media/contour/USAGE.md)): one object, whose knobs
      are a listener's. Target example: `examples/contour_first.cpp`: a recording with
      much more deep bass, and room made for it, in one line.
      - [x] `enhancer`, with its two knobs from 0 to 1, `yellow`, `orange` and `red`, and
            `room` (decision 0260).
      - `vtr::audio::apply(*band, vtr::audio::gain(-vtr::contour::room(orange)), orange);`
        breaks 3: the room is for the worst tone, so most recordings get softer than they
        must. Wanted: a call that makes just the room that this recording needs.
      - Holds 1: one line in a chain, or around a whole file.
      - Holds 2: a setting is one word, and the middle stays as loud as it was.
      - Holds 4: the knobs turn while the music plays, from no change at all to the most.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/dynamics.cpp`, `tests/test.cpp`.
- [ ] `text-grid` ([guide](../libraries/media/text-grid/USAGE.md)): text at a place, more
      letters, and what was drawn. Target example: examples/grid_target.cpp (new): a
      thermostat on a small display, its temperature changed in place, "Küche" in its
      title, and only the rows that `paint` names sent.
      - "glyphs beyond the font" breaks 4: wanted Latin-1 at least, as an option, and a
        font of the program's own.
      - "Cursor movement, escape sequences" breaks 4: wanted
        `screen.put(3, 10, "21.4 °C", {});` in rows kept free of the log.
      - `if (!std::ranges::equal(now, old)) {` breaks 5: wanted
        `for (const auto rows : screen.paint()) display.send(rows);`.
      - `const char32_t c = tg::font_8x16::code_points[screen.at(row, column).glyph];`
        breaks 2: wanted `screen.text(row)`.
      - `const framebuffer_view view{` breaks 2: wanted
        `framebuffer_view view(pixels, {.width = 480, .height = 160}, rgb_888);`, which
        would also check the size of `pixels`.
      - `log::logger<log::config, to_screen> logger{vtr::time::clock_ref(clock), to_screen(sink)};`
        breaks 1: wanted `auto logger = log::to(clock, sink);`.
      - Holds 3: another display is another view, and the log and its task are added
        without a change to the grid.
- [ ] `raster` ([guide](../libraries/media/raster/USAGE.md)): a drawing said once, and shapes
      with corners. Target example: examples/raster_target.cpp (new): the tide gauge of
      `examples/raster_file.cpp` with its line told once, and an arrow at its last value.
      - `line.stroke(places, 3, raster::ends::round);` breaks 1: the program says it twice,
        once to count. Wanted: a call that takes the drawing and a way to get memory, such as
        `raster::shape line(width, height, draw, get_bytes);`.
      - "corners (a curve is always smooth" breaks 3: wanted `shape.fill(corners)`.
      - Holds 2: a line is one call with its places and its width, and a share is a number
        from 0 to 1.
      - Holds 4: dashes, ends, areas and columns are there for who asks, and pixels of any
        kind.
      - Holds 5: no example reaches inside the library or works around a defect.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 20, contour (guide):
  - [ ] How strong the default is, and whether the treble's curve is right, is for the
        owner's ears (`examples/contour_listen.cpp` writes files to hear). Phase 13d,
        section 5, has it.
