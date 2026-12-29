# 0245: A place on a medium that a program owns, and a card that comes and goes

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 7)
- Governs: `libraries/storage/`

## Context

A program that keeps a few bytes on a disk or in flash, or a line in a file on a card,
writes most of it itself today. The guides of 12l show how that goes wrong:

- **Somebody else's data.** Two examples of ours wrote over whatever they found. They
  refuse now, by a dozen lines in each copy, and know their own data by a checksum alone.
- **Two power cuts.** The settings in flash read each copy 16 times. With cells that keep
  a half written value until the next start, 126 of 4,800 double cuts lost everything.
- **A failed flush** (decision 0241). The loop that gets a file safe is 20 lines: sync,
  `abandon()`, mount, repair, write again. Few people will write it.
- **A card in a slot.** `sd_log.cpp` takes 46 lines to look for the card, read its table,
  pick a partition, mount, look whether a repair is due, size a bitmap, and unmount
  whatever happened. An early version of it repaired a stranger's card.

The wishes are Claude's, from writing the guides, and the PC lead chose among them. The
owner has not asked for them. The lead accepted the design on 2026-12-24 with amendments,
which stand in it below. The flash half of item 3 failed its first test; the lead accepted
its second form, with the promise that it has now. Building `kept` changed items 3, 6 and
19 once more, as they say. What binds is the owner's: allocation succeeds until the
machine runs out, a limit belongs on the work that is let in, and what is not used costs
nothing (`INTENT.md`).

The target programs were written out in full before the library: commit `8ffdb1497` has
all four. Those for flash and for blocks are `kept_first.cpp` and `kept_score.cpp` now, in
`libraries/storage/kept/examples/`. Those for a card and for a file are `sd_log.cpp`, in
`libraries/storage/sd/examples/`, and `fat_station.cpp`, in
`libraries/storage/fat/examples/`.

## What others do

Read on 2026-12-24; nothing is copied.

| | what it does | taken | not taken |
|---|---|---|---|
| SQLite's rollback journal (sqlite.org/atomiccommit.html) | makes the old pages safe, then writes; a cut leaves a journal that the next start plays back. The header's page count is written after the content is flushed | the mark that says "complete" is written after the content is safe, and apart from it | playing back: a person may have changed the file on a PC since, and it would be undone |
| SQLite's write-ahead log (sqlite.org/walformat.html) | appends; the scan stops at the first wrong checksum | for a log, later | the checkpoint, and a second file that has to stay beside the first |
| littlefs (its DESIGN.md and SPEC.md) | two blocks in turn, a revision count compared as a sequence, a CRC, a magic string; a checksum over the erased bytes behind a commit finds a write that was broken off | the pair, the count, a name in the record | its forward checksum: it finds a place not to append to, and we never append behind a cut |
| Android's `AtomicFile` | writes `NAME.new`, syncs, renames over the old file | the new file beside the old one, readable by a person | its trust in the rename: FAT and exFAT have none that is atomic |
| Zephyr's NVS | data first, then its entry; writes nothing when the value has not changed | both | many keys in one store: that is a larger thing |

## Alternatives

- **`block::kept` and `flash::settings`, one in each library.** The protocol is the hard
  part, and it would be there twice. The libraries do not know each other, and should not.
- **Three copies in turn on flash.** It cures the double cut and costs a third erase unit.
  Some orders of three cuts still lose, by reasoning. Item 3 needs two units.
- **One more mark at each confirming**, as this record had it first. It loses at three
  cuts (item 3).
- **`volume.keep(path, bytes)`**, the wish in 12m and mine. It is on the wrong object:
  after a flush that lost bytes the volume has to be mounted anew and repaired, and it
  knows neither its partition nor any memory for that.
- **The bytes twice in two private files** (fat's guide did it). It is safe, and no
  person can read the settings on a PC.
- **A journal file with a checksum, played back at the next start.** No rename is needed.
  But when the owner has edited the file on a PC meanwhile, the program undoes that in
  silence.
- **`mount(card)` as a second overload of `fat::volume`.** The volume would need a flag
  that says whose memory it has, and a destructor. Every program with a volume would pay
  for it.
- **A drive that repairs whatever it finds.** A repair deletes what it cannot place. On a
  stranger's card that is the dangerous choice, taken by nobody.
- **The first partition of the table.** On a disk from a PC that is often the system's own
  start-up partition, and it is FAT.

## Decision

### Kept values: a new component `kept`

- **1. `kept::value<T>(medium, {.at, .name, .version})`** in `<vtr/kept/value.hpp>` gives
  an object with `load()`, `save(value)` and `claim()`. `medium` is any `io::block_device`
  or `flash::device`. `at` counts blocks on the one and erase units on the other. `T` is
  trivially copyable. Making the object reads nothing and allocates nothing. The wish
  `flash::settings<thermostat> kept(flash)` cannot be: C++ deduces all of a template's
  arguments or none, so a function names `T` and deduces the medium.
  - `load_or(otherwise)` is there as well. GCC 14 refuses
    `(co_await kept.load()).value_or(settings{})` in a function template.
  - On blocks each copy has 4096 bytes, or `.room`, and its mark (item 3) 4096 more, so a
    place is 32 blocks of 512 bytes or 4 of 4096. There `at` has no default: block 0 is a
    partition table's. It has to be at a multiple of 4096 bytes, and another one is
    refused: a disk that reports blocks of 512 can have sectors of 4096, and a cut damages
    a whole one.
- **2. The place says whose it is.** Each copy begins with a head: a mark of the format,
  the program's name in full (at most 32 bytes, so that a person who looks at the bytes
  can read it), the version, the number of the save, the size, and a CRC-32 of all. A
  place that has neither copy with this name is `foreign`, and nothing is written. Two
  things free it:
  - `claim()`, which takes it whatever is there, for a person to ask for;
  - on flash alone, both units all ones, as on a new chip. A block of zeros is no such
    sign: files have many.

  A place with a whole copy of another name beside one of its own is `foreign` as well:
  two places overlap there, and the next save would erase the neighbour's. On blocks a
  save also looks for such a copy where it will write its mark: two places set 4096 bytes
  apart meet there.

  What a power cut leaves of the very first save, or of a `claim()`, may be `foreign` too,
  since nothing on the medium tells it from somebody else's data. It takes another
  `claim()`, so a device that nobody can reach later gets its first save where it is made.
- **3. A copy is written over only when the other one is known to outlast it.** After a
  start a program cannot tell a copy that was reported as saved from one that only looks
  whole today. So a mark behind each copy says it, written once the copy is there to stay.
  - On blocks a save writes the copy, flushes, writes the mark into a sector of its own,
    and flushes. A mark that can be seen proves that its copy was durable before it. The
    newest whole copy is in force, with its mark or without. The next copy goes beside it
    when its mark is seen, or when this object saved it. It goes **over** it when the mark
    is missing or cannot be read: then its save never returned, and the one beside it may
    be the value that was reported.
  - "When the other copy is not whole, write over that one" needs no mark. A copy is only
    ever written over when the one beside it was seen marked, so the one that is left is
    safe. That holds also for a mark that was seen in the disk's cache and is then lost.
  - The mark carries the CRC and the rank of its copy, so an area's older mark does not
    count for its new copy.
  - **This record's first rule for blocks was wrong.** It wrote the copy in force again,
    the same bytes to the same place, because a cut there leaves old or new bytes, which
    are the same. A disk that checks its sectors leaves neither: the torn sector cannot be
    read, and it was in the only good copy. As soon as the model had such sectors, 26 of
    1,080 runs with a single trouble lost a finished save. That rule is the block guide's
    `make_sure` too, whose examples go with this work.
  - On flash a copy counts only with a mark in a page of its own, programmed after the
    copy's program has succeeded. (This record said "in a program unit". Some chips damage
    the whole page that they were programming, and marks that share one lost 200 of 1,000
    single cuts. The page is a setting, `.page`, 256 bytes unless told otherwise, for
    microcontrollers whose erase units are small.) So a mark that can be read proves that
    the copy was complete, even if the mark itself is weak: half written, and readable at
    one start and not at the next. Confirming programs **two** more marks behind the last
    one that shows.
  - A mark carries a **rank**, and the copy with the highest one is in force. A new copy
    ranks 3 above the one in force, and each confirming mark 2 above the mark before it.
    So a copy that has been confirmed ranks above one that showed at an earlier start,
    does not show now, and is about to be erased: a unit that is erased in part can read
    as it did before.
  - **No three broken saves in a row lose a value**, wherever each is cut and whatever the
    cells show at each start. A save that returns starts the count again. The ground is a
    model of half written cells and not a chip: no real one has been cut yet. In that
    model an exhaustive search ends by itself: 16,770 states, none of them with a loss,
    and no start leads to another one. Four broken saves can lose everything: 4 of 360,000
    random runs of four cuts, and none of 240,000 of three.
  - **No rule holds for any number of cuts**, as this record first claimed by reasoning.
    After a cut the chip can show what it showed before. The program, which remembers
    nothing, then does the same step again, in cells that are spent, and is told that it
    succeeded. Each further mark buys one cut more, for one small program at the first
    save after a start.
  - One confirming mark and no ranks, this record's first rule, lost 178 of 230,400 runs
    of three cuts. Two ways lead there. The confirming mark is cut and does not show, so
    the next start programs its unit again. Or a copy that was erased in part shows again,
    with the higher number.
  - A copy needs **nine places for marks**: its own, and two for each of four saves, three
    broken and the one that ends. With seven the search finds a loss at three cuts. A
    value for which there are fewer is refused as `no_room`. When all are used, `save`
    goes on without confirming, which is past what is promised.
  - A rank comes from the medium. One so high that no other can follow is `damaged` to
    `save()`, and `claim()` starts the count anew.
- **4. What `load()` gives**: the newest complete copy; nothing for a place that was
  claimed, or a chip that is blank, and never saved. A value whose save did not return may
  be seen, and the one before it again after a second cut.
  - **When the medium cannot read one copy and the other is whole, `load()` gives that
    one.** By far the most likely reason is the save that was cut, whose old value is the
    right answer. This record first made it a failure, since the unreadable copy may be
    the newest; then every cut on an ordinary disk ended in `claim()`, which threw away
    the good copy.
  - **It is told apart from a finished save whose sector went bad later**, for which the
    value is the one before. The marks behind the lost copy say which it was. A cut tears
    a copy before its first mark is written, so there the area still has older marks or
    none: the value is right, and nobody is alarmed. A mark that ranks above the copy in
    force belongs to a save that had got its copy onto the medium. After that load
    `may_be_older()` is true. It is true as well when a mark cannot be read either, and
    for a copy in flash that the chip says it cannot read. A copy that reads but whose CRC
    is wrong goes by the same rule. In flash its size may be the part that is wrong, so
    marks are looked for wherever one can begin; that costs a read of the whole unit, in
    each load while one of the two copies is not whole.
  - A new copy ranks also above such a mark of the area that it goes to. Else the same
    value saved again could have the very bytes of the lost copy, and the old mark would
    speak for it before it is on the disk.
  - `save()` goes on: it writes over what cannot be read, which mends the sector, and
    leaves the good copy alone. It does so also for an equal value.
  - Nothing whole beside an unreadable copy: `io_failure`, and nothing is written.
  - Each read is tried twice, and the copy in force is read once more before it is given.
    So a device that goes away between the two copies is a failure and not an old value.
  - Only `io_failure` with the code `io_failure` counts as "of the medium". Everything
    else is thrown, and nothing is decided from it. What each device says:

    | | a sector that cannot be read | gone, or not answering |
    |---|---|---|
    | `nvme` | `io_failure` | `closed` after a fatal state, `timed_out`; the request that meets the fatal state says `io_failure` once |
    | `usb` storage | `io_failure` (medium or hardware error) | `not_connected`, `closed`, `timed_out` |
    | `sd` | `io_failure`: a card that cannot correct a block sends nothing, so the driver asks for its status (it said `timed_out` before this work) | `timed_out`, `not_connected`, `not_found` |
    | `virtio` | `io_failure` | `io_failure` for the requests under way, then `closed` |
    | StorVSC | `io_failure`, also for a disk that is not ready in time | `io_failure` for an unreachable host or a disk that is gone |
    | Linux, `uring` | `io_failure` (`EIO`) | the same |
    | flash on SPI | cannot be: a read checks nothing | a part that is gone reads as ones |

    Where both columns say `io_failure`, the later reads tell them apart: a device that is
    gone fails those too. One that is back within a load is taken for a bad sector, and a
    cached read on Linux hides it (the README's hazard).
- **5. A changed `T` is a new version.** `load()` of another version fails with
  `other_version`, and so does `save()`. `load_as<Old>(version)` reads it, and what has
  been read may then be replaced. Without that rule a program that was put back to an
  older version would wipe the newer settings and say nothing.
  - **The same version with another size** is `other_version` too, and its text names both
    cases: "what is kept here is of another version of the program, or its type was
    changed". Never `foreign`, whose advice, `claim()`, would throw a person's settings
    away.
  - **`T` has no unused bytes**, which the compiler checks (`std::bit_cast` to
    `signed char` in a constant expression; tried with both compilers, floating point
    members included). So a member that is added always changes the size, where it could
    slip into the padding. It also makes the comparison of item 6 exact. `T{}` has to be a
    constant for it.
  - Two members of one size that change places, or a number that gets another meaning, no
    check sees. The guide says so: then change the version by hand.
- **6. A `save()` of the value that this object saved last writes nothing.** A chip wears
  out by erases. **The first save after a start writes a copy all the same.** On blocks
  the mark that it reads may be in the disk's cache only. For flash this record let it
  only confirm, and that loses the value at two cuts: the other unit can hold a mark of an
  earlier broken save, which does not show at this start and outranks the confirming marks
  at the next. Only the erase takes it away. So a device that wakes, saves and sleeps
  compares with what it loaded.

### A drive: a card or a disk with its volume

- **7. `fat::drive drive(card, options)`** in `<vtr/fat/drive.hpp>`, and `exfat::drive`
  alike. It takes the whole disk, in the form that throws (decision 0096), and gives the
  volume underneath the old form that it still wants, so no program names `legacy` again.
  The shared part is a component `drive`, which names neither file system. In `exfat` a
  file is a set of entries under one checksum, so a torn write can hide it (`corrupt`)
  until a repair, which the next call that opens the drive for writing makes.
- **8. A call on a drive that is not open opens it, does its work and closes it.** So
  between two calls the card may be another one, and nothing is remembered. `open()` keeps
  it open until `close()`, for a program that writes often. After a failure of the device
  the mount is over, and the next call looks for the card again. `forget()` ends a mount
  without a write.
- **9. Opening looks for the medium** (`find_medium()`, which `usb::msc::disk` has and
  `sd::card` gets as another name for `init`), **reads the table, and takes the volume**:
  the whole disk where there is no table, else the only partition that holds this file
  system. The start-up partition of a PC is passed over. Two that fit are an error,
  `which_partition`, and `.partition = u"data"` answers it (a GPT's names are UTF-16). A
  table whose first copy is damaged is refused, since the second may be old. The device is
  asked to look only when it has no blocks, or when the first read fails, and then once: a
  medium that is there costs no request. **A call that only reads mounts
  read-only**: `load` on a closed drive, and `open({.read_only = true})`. It writes
  nothing, so a card that is pulled then, a stranger's too, is as it was. It also reads a
  card that needs a repair.
- **10. It repairs only what is the program's.** `.ours = "/weather.csv"` names a file. A
  volume that needs a repair gets it when that file is on it (also a damaged entry of its
  name, or the file beside it of item 14), and else the call fails with `needs_repair`, as
  it does without the option. `last_repair()` gives the report once. It is the library's,
  with the number of files that lost their end. The repair cuts such an end off;
  `.keep_tails` is not offered ("Not now").
  - **The file's name is all that tells whose the card is**, so it has to be one that only
    this program has. `/settings.txt` is on strangers' cards too. The header says this at
    `.ours`, and the examples take such names.
  - **`repair()` is a person's word that the card is theirs.** It repairs the volume that
    is found, and formats nothing. The text of `needs_repair` names it: "the card was
    pulled out while something was written, and nothing shows that it is this program's:
    if it is yours, repair() it".
  - **A first use that is cut can need it.** The volume is marked before the file's entry
    is on the card, so a card can be left marked and without the file. That is no
    different from the card of a stranger that was pulled out of a camera, so the drive
    does not guess. It keeps the case rare: `erase_and_format()` leaves the `.ours` file
    on the new volume, empty and safe, so a card that the program made is always known.
    Only a card from a shop asks for `repair()`, when its first use of all was broken off:
    by a pull, or because the volume could not be unmounted.
- **11. Nobody's disk is formatted by a retry.** `erase_and_format()` and
  `erase_whole_disk()` are the only calls that do it, and their names say so. The first
  takes the volume that `open` would take, and leaves the other partitions. When none
  holds this file system it takes the only partition of a type for files; a cut in the
  middle of a format leaves such a one, and a second try must not take the neighbors for
  it. It takes a whole disk that has no table, or an empty one, and erases nothing when
  two fit, when all partitions are for something else, when none has the name in
  `.partition`, or when the table is damaged. The second erases the whole disk whatever is
  on it, for a person who has said just that. One call for both was the alternative, and
  it let a button for "this card" erase another system's partitions. An open that finds no
  volume says what is there: `partition::identify(disk)` tells a table, FAT, exFAT, NTFS,
  nothing known and "something else" apart. That is also the answer to the partition
  guide's wish for four answers.
  - It reads the first 34 blocks (the MBR, and the GPT behind it), the last 33 (the second
    GPT), and block 2048, where most first partitions begin.
  - It has two answers more than that list: `empty_table`, an MBR without partitions, and
    `lost_table`, a GPT whose block 0 is gone.
  - `nothing_known` is a disk with only zeros, or only ones, in all of these. Its text is
    "nothing known is on this disk": most of it was not read, so no text calls it blank or
    advises to format it. A second GPT without the first is a damaged table.
  - A table that is damaged, in one copy or in both, had partitions that somebody may want
    back, so only `erase_whole_disk()` erases such a disk.
  - **A disk without a table is erased whole only if nothing speaks against it**, and **a
    format that was cut short is not somebody else's disk.** What is looked at for the
    first, and how a format is known again after a cut, is decision 0267's.
- **12. `append(path, bytes)`** makes the file if there is none, and returns when the
  bytes are safe. **`keep(path, bytes)`** replaces a file whole. **`load(path, memory)`**
  gives the bytes, or nothing for no such file. The caller's memory is the limit on what a
  stranger's file may cost; a longer file is an error, and is not cut. The caller holds
  the bytes until the call returns, so the drive needs no memory for them.
  - The limit holds for the files beside a name too (item 14): a longer one is not read
    for its checksum, and more than eight of them are damage (`corrupt`). A stranger's
    directory could else be full of them, each 4 GB long.
  - **`holds(path)`** says whether a disk has a file, for "take the stick that has this
    one" (decision 0246). It belongs here and not in the program: a file that a cut left
    beside its name counts too (item 14), and only the drive tells a stranger's disk, for
    which the answer is no, from a device that failed, which is thrown.
  - **`append` finishes a `keep` that a cut broke off**, by item 17, before it makes a new
    file. Otherwise the new file would hide the bytes that stand beside its name.
- **13. After a failed flush `append` and `keep` go on by themselves.** Each syncs first.
  When that says `writes_lost`, the loss is of other writes: the call throws, and has
  changed nothing. When its own sync says so, it mounts the volume again, repairs it, and
  writes once more, at most five times. `append` first cuts the file to the length that it
  had when the call began, so no line is there twice; a file that is shorter than that is
  an error. It does not look for the card again: a card that was exchanged meanwhile ends
  the call. File handles that the program had open end with that mount, and say so
  (decision 0241). Once a call has returned, only the new bytes are right, after any later
  cut.
  - **A call that runs out of memory in the middle** can leave clusters that no file has.
    An open drive remembers it, and mounts and repairs before the next call or at
    `close()`, so it never leaves them behind a mark that says clean. A drive that was
    opened for reading refuses the change before anything of that begins.
  - **When only the unmounting fails**, after a call whose bytes are safe, the call
    returns. A throw would have the program write them twice. The next call finds the
    mark.
  - **`drive.volume()` is the volume of an open drive**, for what these calls do not do:
    list the files, read a long one in pieces, delete an old one. It is `fat::volume` with
    all that it has, and its calls give results until 13j's E9 (`fat_target.cpp` shows
    such a task).
  - The reference is good from `open()` until `close()`, `forget()` or a failure of the
    device. It is the same object after this item's new mount. On a closed drive
    `volume()` throws `state_conflict` (`closed`).
  - A `file` or a `dir_cursor` ends with its mount. Its calls fail with `invalid_argument`
    then, and never reach another file: open it anew. An `append` or a `keep` can mount
    again, so a list that deletes or appends as it goes starts over when it gets that
    answer.

### How `keep` replaces a file

- **14. The new file stands beside the old one**, whole and synced, under its name with
  the CRC-32 of its bytes and `.new` behind: `/settings.txt.1A2B3C4D.new`. Then the old
  one is removed, which is durable (both READMEs, point 2), and the new one is renamed.
  The program, and `load`, read by one rule: **the file at the path when it has bytes;
  else the one beside it, if its bytes have the checksum of its name.**

  | the cut comes | on the card | `load` gives |
  |---|---|---|
  | while the new file is written | the old one, or none; a part beside it | the old one, or nothing |
  | before the old one is removed | both | the old one |
  | after that | the new one beside | the new one |
  | within the rename | the new one under one name or two | the new one |

- **15. That answers `exfat`'s rename that was broken off.** Its repair keeps either of
  the two names, and nobody can say which. Here either is right, because the old file has
  gone before. The other cure, a rename that is atomic, neither file system can have.
- **16. `fat` gets `rename`**, in `exfat`'s order: the new entry, then the old one goes.
  The new entry is written whole, with cluster, size and times, into a slot that still
  says deleted. Then one byte makes it count, and then one byte deletes the old one, each
  with a sync, so there is nothing in either that a torn sector could mix. (Giving a live
  entry its size last, as a new file gets it, was the first plan. A torn size there would
  leave two entries that differ, which a repair cannot settle.) Between the last two steps
  two entries name one chain, which `fat` had promised never to leave (README, point 5):
  that promise has this one exception. Its repair empties the entry that it finds second,
  and the rule of item 14 reads past an empty file. A program that calls `rename` itself
  has to look for both names, as the README says (point 11).
  - A directory keeps its place: in another one its `..` would have to change, and could
    be torn. `rename` refuses that with `unsupported`; nothing here needs it.
  - **The new file of `keep` is made in the same way**, by `fat::volume::create()`: its
    entry is whole on the disk before one byte makes it count. `open()` with `.create`
    writes the long name's entries first, and 3 of 800 cuts left an empty file with a
    short name only, `STATIO~1.NEW`. A later call could not have taken that away: nothing
    in such an entry says whose it is. So none is made, for one flush more in each `keep`.
    A torn part of a long name can be read as a file as well, with a senseless name, where
    the directory had no long name before. `create()` and `rename()` first mark such slots
    as parts of a name, for one more flush there. A test with a name of 124 characters
    found that one; `rename` had it since item 16 was built.
- **17. The next `keep` tidies up,** and an `append` before it writes: a cut in the append
  can make the file look empty or damaged, and a file left beside it from an earlier
  `keep` would then pass for it. When the path has bytes, a file beside it goes; when it
  has not, the rename is finished first. A person who changes the file on a PC wins,
  because the path comes first. The exception: somebody who empties it there, after a cut
  and before the next `keep`, gets the bytes back. **After a cut a PC may show only
  `settings.txt.1A2B3C4D.new`**, until the next `keep`. The guide says so where it
  introduces the call.

### Memory

- **18. The drive takes its memory while it is open**, from `alloc::pages`, and gives it
  back: the volume's sectors (4 KB at blocks of 512 bytes), 4 KB for the name beside and
  for reading a file whose checksum it needs, `exfat`'s table of letters (8 KB), and
  during a repair its bitmap, which goes by the volume's clusters: 488 KB for a card of 32
  GB as `format` makes it. A device that shut down (`closed`) may still write to its last
  buffer, so the memory of such a drive is not given back, and the next mount takes other
  memory. Pages start where every device wants its buffers. There is no size to choose. A
  program that has to choose takes `fat::volume` with its own spans, as today: that type
  does not change, and a machine too small for the bitmap learns it as `out_of_space` with
  the volume still readable.
- **19. `kept` takes one buffer for each call**, straight from `alloc::pages`, and whoever
  has the lease last gives it back: the call, or the device at the end of a request whose
  task is gone. No pool is needed, which this record had, and no object that outlives the
  request.

### A second copy

- **20. A volume that writes never reads from a copy, and a volume that reads from a copy
  never writes.** FAT32 and exFAT have their first block twice, and FAT its table. A copy
  can be older than what it stands for, or of a volume that was there before.
  - `load()` and `append()` take none of the first block's: they refuse with
    `first_block_lost`, and the text names the call that helps. Reading by it unasked, as
    this item had it first, gave the files of a disk's earlier owner as this one's.
  - `open_from_copies()` reads by every copy and is never written to. The caller has said
    that wrong bytes are better than none.
  - No call writes the first block from its copy, `repair_from_copies()` neither: it
    refuses, and the person copies the files off and formats. Nothing on a disk proves
    that it is still theirs; a volume that was replaced can fit its old copy in
    everything.
  - A lost sector of FAT's first table is written again unasked in one case: the second
    table with all directories is a state that a cut of this library's own leaves. A dry
    pass of the checker shows that before anything is written.
  - What it costs a program, in bytes of code over the same program before this item
    (x86-64 with Clang 20 and `-O2`; Cortex-M33 as `qemu-cortex-m` builds an image, GCC
    and `-Os`):

    | | FAT, x86-64 | exFAT, x86-64 | FAT, Cortex-M33 | exFAT, Cortex-M33 |
    |---|---|---|---|---|
    | calls `append()` | +39,024 | +19,680 | +21,952 | +9,680 |
    | calls `load()` alone | +8,240 | +9,168 | +3,488 | +4,744 |

    On FAT the dry pass is 10,126 bytes of it, 8,740 on the Cortex-M33: a second
    instantiation of the checker, one that has no code that writes. The alternative was
    one checker with a flag at run time. It would be smaller (not built, so not measured),
    and then only a condition stands between a look at a failing card and a write to it.
    The three largest new functions on the Cortex-M33 are the dry pass's own
    `checker::scan`, 2,482 bytes, `checker::proven`, 2,300, and `checker::find_lost`,
    1,848.

### What a call that waits costs

All of these throw their failures from the first day, also over a library that does not
yet: they are new, so 13j's E9 finds nothing to convert here. `fat`, `exfat` and
`partition` get `domain_of` and `to_errc` beside their `describe`, which E9 needs as well.
`fat::rename` returns a `fat::result`, as its neighbours do until then, and so does
`partition::identify` in `partition`'s form.

| | allocates | a coroutine of its own | fails with |
|---|---|---|---|
| `kept`: `load`, `save`, `claim` | one buffer until the end | one | `foreign`, `other_version`, `no_room` (the place does not fit); the device's |
| `drive.open`, `close`, `repair` | item 18; close gives it back | one, over the volume's | `nothing_known`, `other_fat` and its like for what else is there, `which_partition`, `no_medium`; the table's; the volume's, `needs_repair` among them |
| `append`, `keep` | nothing on an open drive | one, over the volume's | the volume's: `no_space`, `writes_lost`, `io` |
| `load(path, memory)` | nothing on an open drive | one, over the volume's | `too_long`; the volume's |
| `erase_and_format` | as `open` | one, over `format`'s | the volume's |
| `identify` | nothing: the caller's lease, as `read_table` | one | the table's `io` |

An operation of `fat` takes up to 18 KB of frames today and one of `exfat` 22 KB. The
drive's frames come on top: about 1 KB of them wait while the volume works, with both
compilers. Each step has a coroutine of its own, and the volume's calls are awaited in one
place each: awaited where they are needed, Clang makes them part of the caller, and the
frame of `keep`'s step was 26 KB. `drive`'s `tests/frames.json` holds the limits.

No new call takes a token. A save that is broken off in the middle is a failure like any
other, and `io::within` around the device's requests is the driver's matter.

### Side by side

| | `kept.save` | `drive.append` | `drive.keep` |
|---|---|---|---|
| a full card | cannot be: the place is taken | `no_space`; the file is as before | `no_space`: the new file needs room beside the old one, which stays |
| a pulled card | the device's failure; the old value or the new | the same; the lines of earlier calls stay | the same; the old file or the new |
| a power cut | the old value or the new; on flash also after three broken saves in a row, and not surely after four | earlier lines stay, this one whole, in part or not; the next open repairs, and says what it cut | the old file or the new |
| either, in the first call ever on a card that the program did not format | as above, or `foreign` (item 2) | the next call may say `needs_repair` until a person says `repair()`; the card's files stay | the same |
| a pull or a cut while only reading | nothing was written | nothing was written | nothing was written |
| a failed flush | the call fails; the next one looks at the marks again (item 3) | written again, five times at most; else it throws, and what is lost is this line | the same; else the old file or the new |
| somebody else's disk | `foreign`, nothing written | a line is added to a sound card with this file system: a card is made for that. A damaged one is `needs_repair`, nothing written. Another system, or a card with nothing known on it, is named | the same; a file of that name is replaced |

One hazard stays from `fat` (README, point 3): a disk that tears a sector can mix the
bytes of a file's size, and a repair then hides lines that were safe. `last_repair()`
counts it. `append` cannot help that. And a disk that cannot read a sector that a cut has
torn loses a directory with it, which neither file system can help: item 4's promise is
`kept`'s, and not the drive's.

### Not now

| | why | who decides |
|---|---|---|
| `kept::log<entry>`: a ring on flash or on blocks | the guide's log is guarded now, and holds after a cut. A shared one has to answer more: how it is read, what is dropped first, how a restart does not cost a whole unit. It can use the head and the marks of items 2 and 3 once those have been swept | the lead, as the next step of this batch |
| waiting until a card comes (`card.changed()`) | item 8 removes the need for programs that write now and then. For others it takes the detect interrupt of each controller, and a poll where there is none | the lead, with `sdhci`'s owner |
| `.keep_tails` for a drive's repair | it leaves old bytes of the card behind a log's last line, which each reader of the file has to know; a program that wants it mounts the volume and calls `fat::repair` | the lead |
| `simulated_disk`, `at_every_cut` | test tools, a batch of their own. `exec::run(task, disk)` has removed the loop already | the lead |
| `write_gpt`, a table's repair, `table.find` for users | nothing here needs them; `.partition` looks by name inside | the lead |
| the raw side: `disk.write(block, next)`, a `flash.program` that pads to whole units, `spi-nor`'s buffers | `kept` hides them from a program that keeps a value; one that writes blocks or flash itself still has them. So `block`, `flash` and `spi-nor` are not graded anew for `kept` alone | the lead |
| a record format for a recorder (`exfat::journal`) | the log, on a file | after `kept::log` |

### Wishes that were wrong

- `volume.keep(...)` and `volume.mount(card)`: see "Alternatives".
- `mount(card, {.repair = true})`: true for whose card? Item 10.
- `fat::first_of(card)`: the first is often not the right one. Item 9.
- `block::kept` with `co_await kept.save(next)` on a blank block: no block is blank.

## Consequences

The weather station goes from 46 lines around its card to one call, and the settings from
a page to three lines. The examples of `fat`, `exfat`, `flash` and `block` that did it by
hand are gone; the guides explain the hazards that are left.

The order of the work, each step whole by itself: `kept` on blocks and flash; `identify`
and the domains; `fat::rename`; `drive` with `append`, `load` and `keep`, for `fat` and
then for `exfat`. The batch can end after any of them.

Costs accepted: on blocks two writes and two flushes for each save, against one of each,
and 16 KiB for a place; in flash two small programs more at the first save after a start,
and nine pages of each erase unit for marks; on both, at that first save, a whole copy
even for an equal value; for a `keep` 13 flushes of the device on FAT and 7 on exFAT,
against 2 for an `append`, 3 and 2 more for opening and closing, and the file's room twice
(counted by `drive_files_test`). `keep` is for settings and not for films.

The `drive` component depends on `partition`, and `fat` and `exfat` on it, for a header
that a program includes only when it wants it. The CRC-32 was `partition`'s; `kept` cannot
depend on that, so it is in `core` now, and its old header stays as an include.

We revisit item 3 when a flash with error correction gets a driver, or when a real chip or
disk is cut. We revisit item 9's refusal of two partitions if people meet it
often.

## Evidence

`kept` is built, and `drive` for FAT and for exFAT. `kept_power_test` cuts `kept`
at each step, on devices in memory whose cells keep a half written value until the next
start:

- in flash, with program units of 1, 16 and 256 bytes and a chip that damages whole pages,
  and with one that fails half of the reads of what a cut damaged: 0 of 12,000 runs of two
  broken saves in a row lost the value, and 0 of 24,000 of three. With saves that return
  in between, 0 of 6,000 runs with 54,000 cuts;
- on blocks, by a cut in the copy, in the mark and later, by a flush that fails and loses,
  and by a program that is killed between, with and without a new start: 0 of 41,148 runs
  of one to three. A third of them each with torn blocks that read as a mixture, that
  cannot be read, and that take a sector of 4096 bytes with them;
- the search of the model is `libraries/storage/kept/tests/kept_search.py`. Three broken
  saves take it 98 s, so the tests run five starts of it, and two broken saves to the end.

Before that, sketches outside the tree tried the flash half of item 3:

- `flash::memory_device` can now keep a half written value until the next start
  (`unspecified_reads::settle_at_start`). The settings of today lose 180 and 168 of 4,800
  double cuts there, with program units of 16 and 256 bytes, so it finds the fault. (The
  126 above come from a model of its own.) With units of one byte it finds none: each byte
  falls by itself.
- Item 3 on that device, with a cut at every step: 0 of 30,000 runs of two cuts lost, 0 of
  240,000 of three, 4 of 360,000 of four. With one mark and no ranks: 0 of 19,200 of two
  cuts, 178 of 230,400 of three.

`drive` on devices in memory (`libraries/storage/drive/README.md`, "Verification"):

- `keep` and `append` with a cut at each write, in two shapes of a torn sector, 840 of each
  over FAT and 520 over exFAT, and a second cut in the next try: in none did a file have
  other bytes than the old or the new, or a returned call lose any. Over FAT only the file
  beside was there in a quarter. The first form of this found that `fat::remove` could
  leave a file under its short name;
- each request that fails, each frame that is refused, a full card, a card that is pulled
  or exchanged, disks of other systems, and a PC's with its start-up partition.

`drive` on a card of QEMU's, over FAT and over exFAT, with QEMU killed at a random moment
and started again, 220 starts each: no line and no setting of a call that had returned was
missing (`libraries/storage/drive/tests/README.md`, which says what this does not show).

Footprint of whole new names in `fat` (`create_entry`): an image that makes files,
`storage_demo_uefi` (kvm-x86_64), has 384 bytes of code more. `kernel_sd_pci_demo`
(qemu-aarch64-kernel), which has a card and no file system, is the same.

Not measured: the bytes and frames of the target programs against the programs that they
replace.
