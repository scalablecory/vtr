# Phase 20: APIs from their examples, storage, time and media

The part of [phase 12m](phase-12m-apis-from-examples.md) for storage, time, audio, signals
and pictures. 12m says how an item runs and when a component has reached its goal; it holds
here unchanged.

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason.

## Items

### Batch 7, storage (from phase 12m)

*4 done: [in full](done/phase-20-storage-time-media-apis.md).*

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
      - [x] A half written copy that the medium cannot read: (done: plan/done/phase-20-storage-time-media-apis.md)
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
      - [x] A card that was at a PC while the drive was open keeps what the PC wrote (any_drive_away_test... (done: plan/done/phase-20-storage-time-media-apis.md)
      - [x] `erase_and_format()` leaves other systems' partitions (`drive_guests_test`),
            and `erase_whole_disk()` is for who means all of it. A disk whose table is
            damaged, or whose beginning nobody knows, is refused with `may_hold_files`.
      - [x] remove() and keep() take no file of a card that was put in for the open one... (done: plan/done/phase-20-storage-time-media-apis.md)
      - [x] erase_and_format() takes a blank medium that it has looked at (up to 39 MiB), or one whose... (done: plan/done/phase-20-storage-time-media-apis.md)
        - [ ] Data only between the places that are looked at is erased, and so is a system
              that is not in `foreign_marks.hpp` behind a volume that is still whole.
        - [ ] The places of md, LVM, ZFS, btrfs, LUKS, GEOM, DRBD and Apple's marks are from
              their documents and headers: no image of the real tools was tried (they are
              not on the PC).
        - [ ] A program that never erases grew by 864 bytes of code, 0.5 % (`drive_size_1`
              against main at 6fa764adf): most of it tells a first copy of a table that
              cannot be read from a damaged one, and notes the type of the partition.
        - [x] The 38.9 KB of symbols by which an image that erases with a drive had grown are gone: (done: plan/done/phase-20-storage-time-media-apis.md)
          - [ ] A program with an `any_drive` still links all three ways of erasing, since
                `erase_with()` chooses at run time. No image has one.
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
      - [x] A name in every alphabet costs no search for each of its letters: (done: plan/done/phase-20-storage-time-media-apis.md)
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
      - [x] A card that cannot read a sector after a cut, two cuts in a row, a card with another life... (done: plan/done/phase-20-storage-time-media-apis.md)
        - [ ] No copy: the first block of FAT12 and FAT16, a sector of a directory or of a
              file, exFAT's only FAT, which holds the chain of its root. What was in it is
              lost, and is said. Also a sector of both FATs, or the first block and a
              sector of the first FAT together.
        - [ ] A disk of 4096-byte sectors under blocks of 512 loses eight blocks at a cut,
              and refuses to write a part of them: the table's second copy helps no more.
        - [ ] A card that was cut, or whose drive was held open when it met the lost
              sector, is marked as in use, and then the second FAT is held to the weaker
              rule of a cut: a sector of it that is older than one cut could pass.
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
      - [x] A program that only reads links no code that writes (drive_reads_footprint). (done: plan/done/phase-20-storage-time-media-apis.md)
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
      - [x] No other loop on done() has the fault of exec::run (Clang's elided frame with tail calls... (done: plan/done/phase-20-storage-time-media-apis.md)

- [ ] `partition` ([guide](../libraries/storage/partition/USAGE.md)): find a partition by
      its name and open it in one line each, and make a card's table on the card. Target
      example: `examples/partition_first.cpp` with `door.hpp`: the device's settings
      partition, found, opened and made, with no buffer or wrapper. Decision 0272.
      - [x] `partition::describe(error)` has a text for each error, by the shared item on
            errors; the guide's list uses it in place of a function of its own.
      - [x] `partition::identify(disk, buffer)` has another answer for a blank disk, a file
            system without a table, a GPT without its mark and an MBR without partitions
            (decision 0245 item 11). It took the guide's list from one answer to these.
      - [x] partition::read_table(disk) and identify(disk) take any disk, with no buffer and no wrapper; a... (done: plan/done/phase-20-storage-time-media-apis.md)
      - [x] `table.find("settings")`, `part.on(disk)`, `part.name_text()` and
            `part.type_name()`; `partition::open(disk, "settings")` is the first two with
            the refusals that a program needs that writes there.
      - [x] partition::make_table(disk, parts, chance, prepare) in place of a write_gpt: (done: plan/done/phase-20-storage-time-media-apis.md)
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
      - [x] fat::drive (library drive, decision 0245 items 7 to 18): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A drive has one of FAT's hazards still: on a card that tears a sector, the size of
            the file that an `append` is changing can come out too small, and the lines of
            earlier calls go with the repair. `last_repair()` counts it.
      - [x] No cut leaves an empty file under a short name (`STATIO~1.NEW`): `keep` makes the
            file beside by `volume.create(path)`, whose entry is whole before it counts, for
            one flush more (`fat_rename_test`, `drive_files_test`).
      - [ ] `open()` with `.create` can still leave one: 3 of 800 cuts.
      - [x] A drive runs on a card of QEMU's (sdhci-pci, aarch64 virt), over FAT and over exFAT: (done: plan/done/phase-20-storage-time-media-apis.md)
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
      - [x] A log whose size was torn (lost): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [x] A new file in a deleted one's slot (`blocked`): the slot's old claim is cleared
            in a write and flush of its own, only when it has one, whoever deleted the file.
      - [x] A first cluster that is itself mixed (`mixed`): `shared_clusters::copy` settles
            every case of the sweep with all older files intact.
      - [x] A cut during `format` leaves nothing that mounts and is not clean.
      - [x] The README's guarantees 3, 5 and 8 say what holds and what an option has to ask
            for.
      - [x] mixed no longer happens under this library: (done: plan/done/phase-20-storage-time-media-apis.md)
      - [x] Entries behind a directory's end mark, left there by a cut that lost the sector
            before them, do not come back when new files move the end.
      - [ ] A repair of an entry damaged by something else than a power cut writes a new
            cluster and size in one write, so a second cut, during that repair, can still
            mix the number. Not seen in a sweep: found by reading `check_settle.hpp`.
      - [ ] A size torn so that it needs as many clusters as the chain has leaves no trace
            at all: the synced bytes past it are hidden and no report counts them.
      - [x] After format over an exFAT volume, whole or cut short, exfat finds no backup boot sector of the... (done: plan/done/phase-20-storage-time-media-apis.md)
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
      - [x] exfat::drive: (done: plan/done/phase-20-storage-time-media-apis.md)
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
- [x] fat and exfat: (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A volume does not hear of a flush that failed for another volume on the same
            device, unless the program calls `other_flush_failed()`. `partition::slice`
            could pass it on (decision 0241, item 9).
      - [ ] After a failed flush a device may show what it lost. A repair by another
            program, one that was started again meanwhile, or a program that keeps two
            copies in files, believes it: no cure is known (both guides, "When `sync`
            fails").

### Batch 8, time (from phase 12m)

*7 done: [in full](done/phase-20-storage-time-media-apis.md).*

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
- [x] gpsdo (guide): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] "receiver time-jump detection from receiver messages" breaks 4: wanted
        `clock_reading::jumped`, once a receiver in the tree reports it.
- [x] hatproto (guide, decision 0249): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] The firmware refuses `SAVE`, `SURVEY` and the two 10 MHz outputs, sends no
        `cross` record and no marker, and reads no `config` records:
        `platforms/rp2350-gpsdo-hat/README.md`, "Not supported".
      - [ ] `rp2350_board::release_rstidx()` takes index 0 to be one period after the
        timer's value at the release. Every coarse window needs it exact, and the timer is
        not known to a tick against the reference's edge. The twin gives it exactly, so
        only the board on the chip's register models (item F5), or a bench, can show it.

### Batches 11 and 12, audio, signals and pictures (from phase 12m)

*7 done: [in full](done/phase-20-storage-time-media-apis.md).*

Decision 0247 has the design for the eleven audio and signal components, a twelfth,
`audio`, on top of them, the two parts it is built in, and which of the wishes below it
does not follow. Not `color`, `theme` and `text-grid`.

- [x] Part two of 0247, items 14 to 20 (2026-12-24): loudness by BS.1770-6 and the peak
      between the samples, the player, `switcher`, `hold_back` and `contour::enhancer`.
      `contour_wav` keeps the lower calls; the record says why.
  - [ ] The EBU's test signals 7 and 8, and the recordings of ITU-R BS.2217, are not tried
        against `loudness`: they have to be fetched, and their licences looked at.
  - [ ] No loudness range (LRA, EBU Tech 3342).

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
- [x] wav (guide): graded shippable (2026-12-24): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A recorder that was switched off can leave a header that says 0 bytes of
            sound, with all of it behind. `open` takes that for an empty file:
            `filter_hum` writes 0.0 seconds and ends with 0 (tried, 2026-12-26). Wanted:
            read to the end when the file's own size is 0 too, as with 0xFFFFFFFF, and an
            error or a flag when `data` says 0 and bytes follow.
- [x] audio (guide): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] Echo and reverb want memory of the caller's in a chain (0247, "Not now").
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
- [x] audio-meter (guide): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A longer filter in `true_peak`, if it costs little: a reader with 400 samples
            finds up to 1.3 dB more in noise up to half of the rate.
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
- [x] signal-resample (guide): (done: plan/done/phase-20-storage-time-media-apis.md)
      - [ ] A processor without a floating-point unit wants a shorter filter.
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
