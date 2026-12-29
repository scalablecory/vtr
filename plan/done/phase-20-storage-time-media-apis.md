# Phase 20: APIs from their examples, storage, time and media: what is done

Moved word for word from [the open file](../phase-20-storage-time-media-apis.md).

## Batch 7, storage (from phase 12m)

- Under "kept (guide)":
  - [x] A half written copy that the medium cannot read: `load()` gives the good one beside
        it, and `may_be_older()` is true when that can be an older value than the last
        finished save's (`kept_unreadable_test.cpp`, `kept_power_test`; decision 0245
        items 3 and 4). It took a new format on blocks, with a mark behind each copy.
- Under "drive (guide)":
  - [x] A card that was at a PC while the drive was open keeps what the PC wrote
        (`any_drive_away_test`: at each command of a call, in slots with the wire,
        without it, and with one tied to ground), also from the user of `volume()`
        over an `sd::card`. Between two calls an exchange is no failure.
  - [x] `remove()` and `keep()` take no file of a card that was put in for the open
        one (`any_drive_away_test`); a card that is exchanged in a USB reader keeps
        its files also when the reader says only "reset" or its answer is lost
        (`any_drive_reader_test`).
  - [x] `erase_and_format()` takes a blank medium that it has looked at (up to 39 MiB),
        or one whose single partition for files holds a whole FAT, exFAT or NTFS volume
        with no other system's mark beside it, and refuses the rest (decision 0267;
        `drive_erase_test`, `drive_theirs_test`).
- Under "erase_and_format takes a blank medium that it has looked at (up to 39 MiB), or one whose single partition for files holds a whole FAT, exFAT or NTFS volume with no other system's mark beside it, and refuses the rest (decision 0267; drive_erase_test, drive_theirs_test)":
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
    - [x] A disk that has another size after `look()` than before was exchanged, and
          the answer of `is_whole_volume()`, `find_foreign_mark()` and `find_data()` is
          `error::io`: nothing is known. A drive keeps one size for the whole look and
          was never affected. An exchange for a card of the same size only the device
          can tell.
    - [x] `is_whole_volume()` judges block 0 by `volume_in()` again when it is read a
          second time, so that another card's block with 0 reserved sectors, 0 FATs or
          no jump at its beginning is no whole FAT volume (`partition_format_test`).
- Under "drive (guide)":
  - [x] A name in every alphabet costs no search for each of its letters: a `load()`
        took 10 to 29 % more instructions than on 2026-12-25, a `keep()` 19 to 22 %,
        and now 4 to 6 % fewer and up to 1 % more (`drive_bench` with
        `tools/perf/insn.py`).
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
    - [x] `free_bytes()` over a FAT sector that cannot be read counts by the second
          FAT after `mount_from_copies()`, and says `reads_copy` on another volume
          that is only read (`fat_lost_directory_test`).
    - [x] Without tail calls (GCC at `-O0`) the stack does not grow with a file's
          length: the loops of `fat` and `exfat` start a task only for a sector that
          is not in the cache (`fat_stack_test` and `exfat_stack_test` compare 90 and
          900 clusters).
- Under "any-drive (guide)":
  - [x] A program that only reads links no code that writes (`drive_reads_footprint`).
        `kernel_guides_note_demo` holds three copies of a drive, a type of device each,
        and each had grown by about 15 KB (the search beside a damaged partition, the
        exchange of a card, the repairs). One copy only asks `holds()`.
  - [x] No other loop on `done()` has the fault of `exec::run` (Clang's elided frame with
        tail calls; `bug-reports/clang/002-elided-frame-tail-call/`): of 727 sources with
        coroutines, built by Clang 20 at `-O2`, 54 have an elided frame, and the tail
        calls left beside one touch no frame. The look was at the code after all
        inlining, and at no program outside the tree.
- [x] `block` ([guide](../../libraries/storage/block/USAGE.md)): graded shippable (2026-12-27):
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
- Under "partition (guide)":
  - [x] `partition::read_table(disk)` and `identify(disk)` take any disk, with no
        buffer and no wrapper; a disk that throws is read by its second copy too. The
        forms with a buffer stay for `drive` and the images, which answer with codes
        until 13j's E9.
  - [x] `partition::make_table(disk, parts, chance, prepare)` in place of a
        `write_gpt`: it writes on a blank disk only, does nothing where just this
        table is, and the same call finishes after a power cut. `erase_whole_disk` is
        a person's word.
- Under "fat (guide): write a text at the end of a file, or replace a file safely, in one line each, on a volume that needs nothing but its card":
  - [x] `fat::drive` (library `drive`, decision 0245 items 7 to 18): `append`, `keep` and
        `load`, which find, mount and repair the card by themselves, and say what stands
        on a disk without FAT. A power cut leaves the old file or the new one, and no
        line of an earlier call missing (`drive_files_test`).
  - [x] A drive runs on a card of QEMU's (`sdhci-pci`, aarch64 `virt`), over FAT and
        over exFAT: 220 boots each, ended by killing QEMU at a random moment of
        `append` and `keep` in turn, and each next boot found every line and setting
        of a call that had returned. The kill loses no write that QEMU had answered,
        so it is weaker than `drive_files_test`'s cuts. It found that
        `sd::high_speed_card` had no `find_medium()`, so a drive never looked for that
        card (`sd_volume_test`). No image keeps the trial.
- Under "fat keeps synced data when a power cut tears a directory sector, where its caller asks for it (repair_options); the plain repair does not":
  - [x] A log whose size was torn (`lost`): `repair_report::tails` and `tail_bytes` count
        the files whose chain was longer than their size, a `repair_note` names each,
        and `keep_tails` keeps the bytes. An append that was never synced leaves the
        same trace, and nothing on the volume tells the two apart.
  - [x] `mixed` no longer happens under this library: a cluster's number reaches the
        device while its entry claims nothing (size 0, or deleted), for a write and a
        flush more at the first bytes of a file, a new directory and a truncation to 0,
        none for an append. 0 of 5000 cuts cross-linked or refused in each of ten
        sweeps, which gave up to 68 before.
  - [x] After `format` over an exFAT volume, whole or cut short, `exfat` finds no backup
        boot sector of the old volume (`fat_exfat_format_test`). With one FAT and a short
        root directory it mounted the old volume over the new one, after a whole format
        too.
- Under "exfat (guide)":
  - [x] `exfat::drive`: `append`, `keep` and `load` as `fat::drive`'s, with the same tests.
        A cut that tears a directory sector hides the file until the repair that the next
        call makes, and the repair can leave bytes behind the last safe line that are not
        the file's (the `drive` README's hazard); `last_repair()` says so.
- [x] `sd`'s card reports the lock switch: `geometry().read_only`, for a host that is an
      `sd::obeys_lock`.
- [x] `fat` and `exfat`: a `sync()` that succeeds after a failed one is true (decision
      0241): the volume writes again what it still has, and says `writes_lost` when it has
      not. Before, the file was gone after the second, good `sync()` and a power cut in 102
      of 640 runs (`fat`) and 72 of 448 (`exfat`). The dirty flag is on the disk while the
      volume takes writes (`fat_flush_test`, `exfat_flush_test`).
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
      - [x] Every call on a `fat::volume` or an `exfat::volume` that is not mounted says
            `invalid_argument` (`fat_unmounted_test`, `exfat_unmounted_test`).
- [x] Whose disk is it? `whose_disk_test` puts each writer (MBR, GPT, FAT with one and two
      copies, exFAT) over the finished disk of each other one and over a blank disk, whole
      and with a power cut at each write, and asks every reader: the new owner alone finds
      the disk, or after a cut at most one. It found an MBR over a FAT or exFAT volume.
      - [x] `sd` is tested with `exfat` and with an MBR and a GPT (`sd_table_test`).
- [x] `take_free_blocks`, which was copied in five cost examples, is one helper of
      `allocators`' testing headers (`free_blocks.hpp`): `block` does not depend on the pool.

## Batch 8, time (from phase 12m)

- [x] `nmea` ([guide](../../libraries/time/nmea/USAGE.md)): `nmea::receiver` gives a position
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
- [x] `stability` ([guide](../../libraries/time/stability/USAGE.md)): `steadiness` owns the
      past it looks back on, takes its sample interval as a time and offsets with holes,
      and gives each span a range that holds the truth 19 times in 20; `left_alone` does
      the same for a clock without its reference (decision 0249). Examples:
      `stability_first.cpp`, `stability_holdover.cpp`, `stability_known.cpp`.
      - [x] A `holdover` whose history is too small says `history_too_small`, and
        `reset` begins again.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/confidence_test.cpp`,
        `tests/total_edf_test.cpp`, `tests/windowed_test.cpp`.
- [x] `servo` ([guide](../../libraries/time/servo/USAGE.md)): `clock_steering` and
      `controller`, a loop set up by names and units, that says for how long it is at its
      limit and what it refused; `knob` and `between_steps` (decision 0249). Examples:
      `steer.cpp`, `servo_valve.cpp`, `servo_knob.cpp`, `servo_between.cpp`.
      - [x] `knob.learn(code, rate)` keeps the slope through a month at one setting; the
        level follows the oscillator as it ages.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `oscillator` ([guide](../../libraries/time/oscillator/USAGE.md)): `crystal` learns a
      crystal's rate over the temperature, says how sure a prediction is and whether that
      temperature was ever seen, and `compared_to` can be set alone; `steadiest<2>` chooses
      over a span in seconds, in 16 KB for each oscillator (decision 0249). Examples:
      `oscillator_first.cpp`, `oscillator_alone.cpp`, `oscillator_choose.cpp`,
      `oscillator_known.cpp`.
      - Holds 3: another crystal, thermometer, comparison, span and number of oscillators
        are an argument each.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `vtr/oscillator/model.hpp model_config`.
- [x] `timebase` ([guide](../../libraries/time/timebase/USAGE.md)): a moment is printed as a
      date and a time of day, in UTC or at a fixed offset from it; and four units whose
      direction is a word (decision 0249). Examples: `timebase_first.cpp`, without a
      division, and `timebase_wall.cpp`, a timer's moment to the nanosecond.
      - [x] A time that cannot be converted says why in words.
      - Holds 3: another satellite system, counter width, rate or format is a name or a
        template argument.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `robust` ([guide](../../libraries/time/robust/USAGE.md)): `outliers<31>` owns its
      window, takes a `double` and is told its limit in standard deviations; `creep` finds
      a small lasting change, says by how much and since when, and leaves a NaN out and
      counts it (decision 0249). Examples: `robust_first.cpp`, `robust_creep.cpp`,
      `robust_trouble.cpp`.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `clocksim` ([guide](../../libraries/time/clocksim/USAGE.md)): oscillators by the name
      of their kind, each number with its source; `step(s(1), {.steered = rate})`; outages
      that come again; and `clocksim::bench`, a whole board whose receiver can fail
      (decision 0249). Examples: `clocksim_first.cpp`, `clocksim_board.cpp`.
      - [x] `gps.add_outage(hour * 3600, hour * 3600 + 60)` says whether it was kept, and
        the compiler insists on a look.
      - Holds 3: every noise, fault and receiver property is a field, and the program under
        test is the caller's own.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/hat_loop_test.cpp`, `tests/hat_test.cpp`.
- [x] `gpsdo` ([guide](../../libraries/time/gpsdo/USAGE.md)): a quartz by the name of its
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
- [x] `hatproto` ([guide](../../libraries/time/hatproto/USAGE.md), decision 0249): records
      that say what they are (`frame->as<hatproto::epoch>()`), times in units and how good
      they are (`second->good_to()`), `text_reader` for a Pi with only the serial line,
      and two programs for the Pi, `hatproto_watch` and `hatproto_say`.
      - [x] The board's firmware sends `$PVTRX` ("PPS was at your clock X"), within 1 ns of
        the simulator's own count over two hours, and does what `$PVTRC` asks with `BAUD`,
        `DELAY` and `OUTPUT`.

## Batches 11 and 12, audio, signals and pictures (from phase 12m)

- [x] Part one of 0247, items 1 to 13 (2026-12-24): units, files, named filters, effects and
      the chain.
- [x] First numbers of `audio_bench` and `audio_meter_bench`, on a quiet machine, in the
      READMEs of `audio` and `audio-meter` (2026-12-25), and those of `contour_bench`.
- [x] `wav` ([guide](../../libraries/media/wav/USAGE.md)): graded shippable (2026-12-24): a
      sound to a file and back in one call, a recording of any length, a long file block by
      block, and all of it without files too (0247 item 6; the target program is
      `examples/wav_chime.cpp`).
      - [x] `load`, `save`, `open` and `create`; `input` and `output` over a source and a
            sink of the program's; `from_bytes` and `to_bytes`.
      - [x] The reader takes a length of 0xFFFFFFFF and a last pad byte that is missing.
      - [x] Its errors have a text each.
      - The plan had a loop over the file's blocks; `each_block` is a call in its place,
        since a file that is cut off ends a loop as a whole one does.
      - Held by the release check: `tests/test.cpp`.
- [x] `audio-sample` ([guide](../../libraries/media/audio-sample/USAGE.md)): graded shippable
      (2026-12-24): bytes cut anywhere, and the way down to fewer bits with dither (0247
      items 3, 4 and 7; the target program is `examples/sample_pipe.cpp`).
      - [x] `decoder`, `encode` with a `dither`, and `name(format)`.
      - [x] Its errors have a text each.
      - Held by the release check: `tests/test.cpp`.
- [x] `audio` ([guide](../../libraries/media/audio/USAGE.md)): graded shippable (2026-12-24):
      effects by name, for a sound that plays or a whole recording (0247 items 1, 12, 13, 16
      to 19, 23 to 25 and 27; the target program is `examples/audio_fade.cpp`, a garden that
      fades from rain at one sample rate to birds at another).
      - [x] `loudness_of`, `true_peak_of`, `player` and `hold_back`.
      - [x] `limiter{.ceiling = -1_dB}`, which turns down only the peaks.
      - [x] `to_rate(48_kHz)`, and a `player` that takes sounds of any rate.
      - [x] Its times in the README, from a quiet machine (`audio_bench`, 2026-12-25).
      - Held by the release check: `tests/audio_chain_test.cpp`.
- [x] `audio-meter` ([guide](../../libraries/media/audio-meter/USAGE.md)): graded shippable
      (2026-12-24): blocks in, decibels out, and loudness as it is measured today (0247
      items 14 and 15; the target program is `examples/meter_match.cpp`).
      - [x] `loudness` by BS.1770-6, `true_peak`, and `meter<N>` with `rms_db()` and
            `peak_db()`.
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
- [x] `gain-curve` ([guide](../../libraries/media/gain-curve/USAGE.md)): graded shippable
      (2026-12-24): a level in, a factor out, silence included (0247 item 11; the target
      program is `examples/curve_voice.cpp`).
      - [x] `leveler`: `gain(level)`, with `.makeup_db` in its settings. A type of its own,
            since `audio-dynamics` keeps a `compression` for each band and has no use for a
            make-up gain.
      - Held by the release check: `tests/test.cpp`.
- [x] `signal-envelope` ([guide](../../libraries/media/signal-envelope/USAGE.md)): graded
      shippable (2026-12-24): a follower that is given sound and asked how loud (0247 item
      10; the target program is `examples/envelope_needle.cpp`).
      - [x] `follower`: a sample or a block of several channels, `level_db()`, and a hold.
      - [x] `ahead`, the gain of a limiter as a part of its own (0247 item 26).
      - Held by the release check: `tests/test.cpp`.
- [x] `signal-resample` ([guide](../../libraries/media/signal-resample/USAGE.md)): new, and graded
      shippable (2026-12-24): a signal at another sample rate, block by block (0247 items 21
      and 22; the target program is `examples/resample_card.cpp`).
      - [x] `resampler`: `process`, `end`, `needed` and `window_seconds`, all memory inside.
      - [x] Its times in the README, from a quiet machine (`signal_resample_bench`,
            2026-12-25).
      - [x] From 192,000 to 48,000 it takes 3,374,087 instructions for 10 ms, where it took
            5,037,270 (2026-12-25): a place that is a row of the table takes that row. Its new
            times wait with those of `audio-meter`.
      - Held by the release check: `tests/signal_resample_test.cpp`.
- [x] `signal-filter` ([guide](../../libraries/media/signal-filter/USAGE.md)): graded shippable
      (2026-12-24): a filter that keeps its own state (0247 item 9; the target program is
      `examples/filter_heart.cpp`).
      - [x] `chain<N>`: `clean(sample)`, and `change(sections)` while it runs.
      - Held by the release check: `tests/section_test.cpp`.
- [x] `filter-design` ([guide](../../libraries/media/filter-design/USAGE.md)): graded shippable
      (2026-12-24): the filters that people ask for by name, and a look at what they do
      (0247 item 8; the target program is `examples/design_equalizer.cpp`).
      - [x] The filters by name with named fields, `butterworth_low_pass<4>` and its like,
            `bilinear` told the pitch to keep, and `response_db`.
      - Held by the release check: `tests/test.cpp`.
