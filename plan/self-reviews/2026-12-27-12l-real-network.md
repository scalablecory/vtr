# Self-review: a device that joins a real network

## 1. Header

- Date: 2026-12-27, 15:08 to 17:27 UTC. All times below are from the session's log.
- Task: the first programs of `dhcp`, `dhcp6` and `net-config` meet a real server on a
  TAP device; `neighbor::ask` in `net-config-testing`; a decision on `hv::run_machine`.
- Plan: `plan/phase-12l-usage.md`, "First programs that meet something real"; the
  frictions in 12m under `net-config`.
- Branch: `worktree-agent-a55c7f369dc55ff30`, final commit `a46f74a1a`, merged as
  `1465bc6ef`.
- The lead's notes: no conflict but the generated part of `PLAN.md`. Not building
  `hv::run_machine` was right. The fault of `uring::tap_device` went to the Linux lead.
  The round after the merge was still running when this was written, so what it finds is
  not here.

## 2. Process

**The order was wrong in one place: the readers came after the prose.** The three readers
started at 15:40, when the pages of all three guides were written and committed. What they
found was mostly in the code of the examples: a host that left a pointer to a client that
was gone, a program that ended in a panic when its device was deleted, a device that was
made by accident and lost. Each repair changed excerpts, output files and text again
(15:50 to 16:02). A reader with only the example programs and the namespace, before the
first line of the guide, would have found these when they were cheap.

**The first hour's trials by hand were the best part.** Each program was run against
`dnsmasq` with the server late, full, changed and gone, before its test was written. All
of section 2.1 comes from those trials or from a newcomer who repeated them.

**Merging main should have been the last act before the closing build,** with a look at
what else was about to be merged. I merged at 16:05 and again at 16:45, and each merge
made the build that had begun worthless (section 3).

### 2.1 What the real server showed that the simulated one had hidden

Faults in a library:

1. `net-config`: with the cable back after 11 to 16 s, the display said "no address"
   while one was on its way. The lookup of the network that was given up ended after the
   return, and its answer was taken for the new network's. The simulated day had a pull of
   2 s and very long ones, nothing between. Repaired, with a test.
2. `uring::tap_device` takes `EIO` for "deleted". `ip link set down` gives `EIO` too, so
   a card that was down for a moment never sends again. Not repaired, the Linux lead's.
3. `uring::tap_device::open` with a name that does not exist makes a device of that name,
   when the program may (inside `unshare` it may). The program then waits on a cable that
   nobody holds. The examples refuse it; the library does not. The Linux lead's.

Faults in the examples:

4. A deleted device ended the watch programs in a panic (exit 134).
5. A host left its stack a pointer to a client that had ended by an exception. (A reader
   of the code found this one, once a real device could throw there.)
6. A page typed by hand said "4.5", and the fridge read 4 degrees. The simulated page held
   what its author expected.
7. Without a server the display stayed empty for 15 s, which a simulated clock passes in
   no time. It has to say what it is waiting for.

What is true of networks, and the pages did not say:

8. A client that starts a moment before its server loses its first question. With the
   lines pasted at once this was 3 of 4 tries, and the address then came 4 s later.
9. An IPv4 server with no address left says nothing on the wire: only its own log does. A
   client cannot tell it from no server. DHCPv6's server does say so.
10. A pull of 3 to 8 s can cost a name lookup that was under way. The page had said that
    a short pull is not worth a word.
11. `carrier off` and `ip link set down` are two different things. The simulation has one
    "unplugged".
12. DHCPv6 takes 3.2 to 4.6 s to an address, or 6.6 to 7.1 s when the router's answer is
    missed once. A first look after 8 s was too short on a slow start.

One thing was read and not tried: `dnsmasq` is said to refuse an address from another
network only with `--dhcp-authoritative`. The examples use it; the run without was never
made.

The pattern: the simulated server answers at once, always has an answer, fails only in the
ways that its author thought of, and takes no real time. What it hides is **timing between
two programs, silence, middle-length outages, and what somebody else typed.**

### 2.2 Which guides next

I looked at the first programs of `libraries/net`'s larger guides, `tls`, and those of
`topology-linux` and `dns-windows`. Nothing outside those was looked at.

- **`netstack`: first, by a wide margin.** Its first program is the only one of these
  whose cable and both machines exist only in the program. It is the library where items
  4, 5, 7 and 11 would show, and `curl` over a TAP device is already an open line in 12l.
  The guide is the Linux lead's.
- **`tls`: its first program is a client and a server in memory, both ours.** A real
  `openssl s_client` or a real server brings the certificates, the closed connections and
  the refusals of somebody else.
- **`quic`: real sockets, but both ends are ours.** A foreign client is in the interop
  tests and not in the guide.
- **`ntp`'s second program (`ntp_keep`) and `net-config`'s later ones** stay in the
  simulated office. For `ntp_keep` that is right: a clock that drifts for a day cannot be
  waited for. For the coffee machine and "the router comes later" the outages should at
  least have the middle lengths of item 1.
- `dns`, `ntp`'s first, `http`, `web`, `mdns`, `linklocal` and `neighbors` meet a real
  peer already.

## 3. Inefficiency

The session was 139 minutes. Up to the last code commit it took 55 (15:08 to 16:03). From
the first merge of main's async frames (16:05) to the report (17:27) it took 82, in which
no line of the product changed. **The close cost more than the work.**

| What | Minutes | Kept? |
|---|---|---|
| First `warm`, 16:10:55 to 16:32:28 | 21.6 | no: built with a cached option that main had changed |
| Second `warm`, 16:33:04 to 16:44:54 | 11.8 | no: main moved to `45a439270` |
| Third `warm`, 16:45:46 to 17:04:13 | 18.4 | yes |
| Both gate calls, 17:04:17 to 17:23:55 | 19.6 | yes |
| The three readers, side by side, 15:39:52 to 15:49:47 | 9.9 | yes; I repaired beside them |
| Mutations at 16:05 | 5.6 | yes |

So 33 minutes went into builds that were thrown away. What would have shortened it:

- **`check.py` compares the cached options with the preset, and configures again when
  they differ** (the first 21.6 minutes, and a gate that would have passed on the wrong
  option had the lead not noticed). CMake's cache silently wins over a changed preset.
  N147 in `plan/tools.md` has it.
- **A word from the lead before the closing build: "is main about to move?"** The commit
  that voided the second build was minutes away when I started it. A worker cannot see
  that; the lead can.
- **`warm` gives a finished preset's job to those that still run.** It ran three presets
  with one job each. linux-gcc was done at 6 min 14 s and linux-clang at 9 min 57 s, and
  linux-asan went on alone with one job to 18 min 18 s. The sum of its eight parts is
  about 43 minutes, so three jobs that are never idle would need about 14.
- **A look at which presets the gate really needed.** One whole-gate call was priced at
  20 min 26 s and refused, so it was cut in two by hand. That cost little, but the price
  could have been asked before the build.

Smaller ones:

- `usage.py refresh` ran over 180 s, then said for each output file with `...` in it "edit
  it by hand". Five files were edited by hand.
- The footprint diff was first taken on `clipboard_uefi`, which does not link the changed
  lookup. Its +0 proved nothing; `fridge_uefi` was the right one (+400 bytes of `.text`).
  The brief for workers says to look with `nm` first. I did not.
- The tests of the watch programs take about 16 s each, since they wait for real servers.
  Repeating them three times, twice, cost about four minutes in the foreground.

## 4. Rework

| What was done again | Cause |
|---|---|
| Examples, excerpts and outputs after the readers | They read finished pages, not the programs first |
| `clipboard_day` lost Anna's text and said "it is there" | A `Content-Length` counted by hand (42 for 44), and a check that took any answer for a yes. It now asks for `HTTP/1.1 204` |
| A commit went out with an older commit's message, and was amended | One message file name used twice. Write refused it ("not read yet") in the same group of calls as the commit, which went on |
| A mutation entry that was no valid Python | Written without running it |
| Commit refused: a CHANGELOG named a removed header in backticks | The rule is in the brief; I did not think of a CHANGELOG |
| Footprint and four QEMU tests, run again after the last merge | They had also run beside a `warm` that built kvm-x86_64, against "never two builds of one preset". Nothing failed, but the runs counted for nothing |

One thing that did no harm and was still wrong: at 15:15 I ended a hanging example with
`pkill -f` and a pattern of its path. That can match another worker's program of the same
name. The rule is "by PID", and later I followed it.

## 5. The work product

**The TAP headers.** There are not three like it but five, and the lead's count of four
misses `mdns`:

| Header | Lines | What it has |
|---|---|---|
| `libraries/net/linklocal/examples/tap_machine.hpp` | 78 | ring, clock, loop, card, stack |
| `libraries/net/mdns/examples/tap_machine.hpp` | 78 | the same but for one comment line |
| `libraries/net/dhcp/examples/tap_machine.hpp` | 144 | that, and a watched cable, refusals, Ctrl-C |
| `libraries/net/dhcp6/examples/tap_machine.hpp` | 147 | the same but for the stack's options |
| `libraries/net/net-config/examples/tap_board.hpp` | 117 | card and board, no stack |

564 lines for one idea. The two older ones still have the faults that the three newer ones
refuse (items 3 and 4 were not tried on `mdns` and `linklocal`).

How they should become one, in three steps, each useful alone:

1. **The card, in `hal/linux/uring`,** beside `tap_device`, in a header of its own so that
   who opens a plain TAP pays nothing. It opens a device that exists and is up, or says
   which of missing, down and taken it is; it knows whether its cable is in; and `EIO`
   from a device that is only down is not the end. This mends items 2 and 3 for
   `examples/web-app/linux_tap.cpp` too, which opens the same device.
2. **The board, a small component of its own under `hal/linux`** (proposed name:
   tap-board), as `hyperv-board` is one under its own backend. It holds the ring, the
   clock, the loop, the entropy, the card and the token that Ctrl-C sets, and it fits
   `net::board`. It does not belong in `uring`, which stays usable without an executor,
   nor in a portable library, which may not name Linux.
3. **The stack stays in each example.** It is the one part that differs (`dhcp` has no
   TCP, `dhcp6` has IPv6 and room for more addresses), and it is what the reader came to
   see. A board that is a template over the stack's options would hide just that.
   `net-config` needs no stack line, since `net::machine` brings one.

It is worth doing, and before `netstack`'s guide gets its TAP program, which would
otherwise be the sixth. Steps 1 and 2 are the Linux lead's files. I have not checked what
the dependency lists say to an example of `libraries/net` that links a board from `hal`;
they already link `uring`, so I expect no refusal.

**The rest.** `neighbor::ask` is the right size. The lines about a device that is missing,
down or deleted were tried by hand and have no test; they are an open line in 12l, and
step 1 is where such a test belongs, once and not in five places.

## 6. Scripts and tools

- **`tools/usage/usage.py refresh`, a mode for outputs with `...`.** Input: a component.
  It lines up the new output with the old file, keeps each `...` where the lines around it
  still match, and prints only what it could not place. It would have saved the five edits
  by hand, and their second round after the readers.
- **`check.py warm`: share the jobs of a finished preset out again,** as in section 3.
- **`commit_checks.py --commit`: refuse a message file that is older than the last
  commit.** It would have caught the wrong message. One comparison of two times.
- **A namespace trial as a tool:** `tools/netns/example_net.py` has the parts, but by hand
  I wrote the same shell lines again and again (`unshare -rn`, `ip tuntap`, `dnsmasq`,
  start the program, pull the cable at second N, print both logs with their times). Input:
  the program, the server's options and a list such as `3:off 14:on`. Output: one list of
  lines by time. The 11 to 16 s fault was found with such a loop, by a newcomer's chance
  and not by a plan; a sweep over the length of a pull should be one call.
- `mutate.py --since origin/main` selected 377 entries of 18 specs (35 to 109 minutes) for
  a batch that changed few lines of library code. A51 in `plan/tools.md` has it.

## 7. Instructions

- "commit everything, `check.py warm NAME`, and the gate last", and later "Fetch and merge
  `origin/main` into your branch directly before the closing gate". The two are far apart
  in the worker's file, and the order that works is **merge, configure, warm, gate**. The
  file says to build the presets side by side "after the last merge of main", but nothing
  says that a build folder keeps the old value of an option that main changed.
- "For risky code ... ask the lead for a fresh reader when the first tests are green,
  before mutants, documents and gates". It names storage, crypto and lifetimes. For a
  guide the usual order is the page and then the newcomer, so I took it that way. An
  example that is new code has the same need.
- "Measure an image that links the changed code (`nm` it first)" is right, and was not
  followed. It would be better as a line that `footprint.py diff` prints: "no changed
  symbol is linked in this image".
- Nothing tells a guide's writer to try outages of several lengths. The seven questions
  are about input, files and screens, not time.

## 8. Recommendations

1. **code** (the Linux lead's): the card with a watched cable in `hal/linux/uring`, then
   the board component on it, before `netstack`'s TAP program. Section 5.
2. **script:** `check.py` configures a build folder again when its cached options differ
   from the preset (N147).
3. **script:** `check.py warm` never leaves one of its jobs idle.
4. **prompt:** the lead says in the brief, or on being asked, whether another merge to
   main is due before a worker's closing build.
5. **agent:** one line for the close: merge, configure, warm, gate, in that order, with
   nothing between the merge and the build.
6. **skill** (`usage-guide`): the example programs get their reader before the page is
   written; the newcomer still reads the page.
7. **skill** (`usage-guide`): for a program that meets a server, try it with the server
   late, silent, full and changed, and with an outage of 2, 5, 12 and 40 s.
8. **code:** the simulated office's ready-made troubles get a server that answers late, a
   server that is full and silent, and a pull of middle length, so that the later programs
   of `net-config` meet them too.
9. **script:** the namespace trial of section 6, and the `...` mode of `usage.py refresh`.
10. **script:** `commit_checks.py` refuses a message file older than the last commit.
