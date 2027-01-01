# The baseline on the Linux computer

**Ready since 2026-12-31;** the owner says when it starts. At commit `1f4bda637` this passed
on the PC: the command below with `--try`, from a fresh checkout in a new Ubuntu 24.04 with
only the packages named here (48 minutes), and the check table on Linux and Windows (576 of
576 cells each) and for vtr on Hyper-V (190 of 197, no fault). Nobody has yet given the
command at its full length, without `--try`.

You compare three servers of one small shop, on vtr, on Tokio and on ASP.NET Core: how
many requests a second each answers, and how long they take. This is phase 16's item 12.
One command does it, from a fresh checkout to a page of text:

```sh
python3 -u benchmarks/suite/suite_all.py build/res/baseline --division 1/2/4
```

**In this order:**

1. Ask the owner whether the packages of ["What it needs"](#what-it-needs) are installed.
   What is still missing, `build` names with its package.
2. Give the command with `--try` at its end. It builds the programs first (the table says
   how long), and then goes through the other steps in half an hour to an hour, with three
   rows and short loads. It ends the last two steps in the middle once, as Ctrl+C
   does it: "ended by you" in its output is that. "All steps ended well" at the end says
   that everything works here. Its numbers mean nothing.
3. Give the command as it stands above, on a quiet computer.

It has six steps. One that fails ends it, says what to mend, and the same command goes on
there. When it stops at the same place again, move that step's folder away first: it keeps
the starts that ended. `--without STEP,STEP` leaves some out, `--only build,contract,trial,check` is what
may run while the computer is in use.

| Step | What it does | How long |
|---|---|---|
| `build` | builds what is not there, and first names what it cannot build | 12 minutes on the PC with three jobs: 8 for Tokio's two programs, 4 for vtr's two and the load tool; ASP.NET Core's two take less than a minute with an SDK on Linux |
| `contract` | asks each server's two programs whether they do what the contract says, by each version of HTTP that a curl here speaks | 4 minutes on the PC, by all five ways |
| `trial` | goes the whole path for each of 20 rows, with short loads, and looks for one rate of each program | about three quarters of an hour |
| `check` | tries each row by each version of HTTP | 10 to 15 minutes |
| `connections` | looks for the settings with which each server is fastest, for the shop and for TechEmpower's tests; `connections/page.txt` has the rate, P50 and P99 of each start | about 75 minutes, by its own reckoning |
| `measure` | ten starts of each server in turns, `browse` by all five ways: HTTP/1.1, HTTPS, HTTP/2, HTTP/3, and h2c (HTTP/2 without TLS) | about four hours, by reckoning |

**Close what computes** before the last two: browsers, builds, other sessions. They wait
two minutes for a quiet computer and then end.

**Where the four hours go,** reckoned: 80 minutes for the times at 25, 50 and 75 % by each
way, 40 for full load, 35 for fresh servers and databases, 35 for warming them up, 5 for
the one rate for all, and once at the beginning 45 to 55 to look for the rates.

**With less time at once:**

- **Several nights, one page:** stop it with Ctrl+C and give the same command the next
  night. It goes on with the start that was broken off, and nothing is lost.
- **One way a night, a page for each:** add `--ways h2` to the same command, with the same
  folder. The page is in `measure-h2`, and the first five steps are not made again. Each
  way takes some two hours, so all five take ten, not four.
- **A little over an hour:** add `--only build,measure --ways http1 --starts 6`. That is
  one way, with servers whose settings nobody looked for, and it shows only larger
  differences. With fewer starts the page does not say who is faster.

**The division** is cores for the server, the load tool and the databases. `1/2/4` takes
seven, and `lscpu` says how many there are; with four use `1/1/2`, with fewer the suite
refuses. To compare with the PC's page, take the PC's division. `--rows me,db,at-once`
measures other requests, each row as long as `browse`, in `measure-me-db-at-once`.

## What it needs

**All of it comes from the package manager** (the owner, 2026-12-30: "the linux lead will
have things installed through package management, you won't be installing anything manually
with a script"). The owner installs it; the lead installs nothing. For Ubuntu 24.04:

```sh
sudo apt update
sudo apt install postgresql-16 memcached rustup dotnet-sdk-10.0

# MsQuic, which ASP.NET Core needs for HTTP/3, from Microsoft's own package source
curl -fsSL -o /tmp/packages-microsoft-prod.deb \
  https://packages.microsoft.com/config/ubuntu/24.04/packages-microsoft-prod.deb
sudo apt install /tmp/packages-microsoft-prod.deb
sudo apt update
sudo apt install libmsquic

# without sudo, as the user who gives the command: apt's own Rust (1.75) is too old
rustup toolchain install 1.101.0
```

On 2026-12-30 these lines went through in a fresh Ubuntu 24.04 in a virtual machine. They
take about three minutes, apt asks once whether to go on, and to give them a second time
changes nothing. For the rest of the computer they change this:

- **PostgreSQL and memcached run as services,** on 127.0.0.1 at ports 5432 and 11211, now
  and after each start of the computer. The suite does not need them: it starts its own,
  on its own ports, and works beside them. Where nothing else uses them, turn them off:
  `sudo systemctl disable --now postgresql memcached`.
- **`rustup` takes the place of apt's `cargo` and `rustc`,** which apt removes, and it
  says so before. Rust 1.101.0 is then the one that `cargo` runs. Where rustup has a
  default already, that stays.
- **Microsoft's source stays,** and later updates of `libmsquic` come from it. It has no
  .NET 10 for Ubuntu 24.04, so the SDK and its updates stay Ubuntu's.

A curl with HTTP/3 has no package and is not needed: the load tool measures and checks
HTTP/3, and `build` says once that the contract's cases by HTTP/3 are not run.

**Room:** the steps after `contract` refuse to begin with less than 5 GB of free disk, and
all of them but `check` with less than 3 GB of free memory. The builds, crates and data
take about 6 GB.

What vtr itself is built with is not in the list, since this computer builds vtr already.
Tokio's build takes its `cc`.

**The suite takes what the packages bring,** as long as there is no
`~/.local/opt/vtr-bench/debs`, which only the PC has. It starts PostgreSQL and memcached
itself, with its own data, and leaves the services alone. The data and the packages of
.NET go into `~/.local/opt/vtr-bench`, the crates where cargo has them. A build may be
stopped at any time and given again.

**The versions may differ from the PC's,** which has PostgreSQL 16.16, memcached 1.6.24,
Rust 1.101.0, .NET 10.0.16 and MsQuic 2.6.0. These lines brought the same on 2026-12-30,
but MsQuic 2.6.5. The page of results names those that ran: say so when one differs. It
has MsQuic's version from the time of the build, so after an update of `libmsquic` build
ASP.NET Core's two programs again:

```sh
python3 benchmarks/suite/servers/build.py aspnet
python3 benchmarks/suite/servers/build.py aspnet-techempower
```

**ASP.NET Core's two programs** are built with Windows' SDK on the PC, and with Ubuntu's
here. On 2026-12-30 Ubuntu's (10.0.116) built them without a warning, and the shop with
the same .NET libraries to the byte. A later SDK may warn of more, which stops the build:
send its message, and `--servers vtr,tokio` compares two meanwhile.

## When something comes between

- **You stop it** (Ctrl+C): the servers and databases end with it, and the same command
  goes on. It keeps each start that was finished and makes a broken one again.
- **You take a newer commit:** its programs are others, so take a new folder too, also
  between `--try` and the measurement. The old one is refused before the first step, or
  after the build when there is one.
- **It became busy meanwhile:** the page names the programs. When its first line says that
  its numbers say nothing, take a new folder: what is there is not measured again. When
  it happens in `connections`, that step makes its other starts and then ends the command;
  the same command makes only the busy ones again.
- **A server fails in a start:** that turn is made once more at the end, with all servers,
  and the page names the start and the reason. When it fails again, the page has the
  reason in place of its numbers.
- **To see why it failed,** read `said-tokio.txt` (`said-vtr.txt`, `said-aspnet.txt`)
  beside the page: what the server and memcached printed last in each start, and what
  PostgreSQL called an error, under a line with the time at which that start ended. Good
  starts are in it too, and one that printed nothing has no line. The numbers of the
  failed start and what the load tool said are in the folder `failed` there. Send both.
  The folders of `trial`, `check` and `connections` have such files too.
- **A server does not do what the contract says:** `contract` ends the command, names the
  case, and has the output of all cases in its folder. Send it. `measure` begins with the
  same question for a shop that has other settings by then, a minute for each. One that
  fails there has this reason on the page, in place of numbers, and the others are
  measured.
- **The check's table** (`check-.../page.txt`) has four words. `ok`: it works. `1 of 3`:
  the server is full with the first of its three shares, which is a result. `open`: its
  share moves too much by itself for 20 seconds to tell, hit or miss; the page has the
  command that asks that cell again, in another folder. A number alone, as `2)`: a fault,
  with its reason below. Only a fault, a cell that was never tried or more than 5 open
  shares end the command. The page always says how far each server's share moved: send it
  when one moves much more than the others.
- **vtr by HTTP/3** has limits still. They stand on the page and in the check's table as
  what cannot be asked, and end no step.

## The long run

This is not part of the command above. It loads each server for 20 minutes by HTTPS, and
says which became slower, kept more and more memory, stood still or filled the disk:

```sh
python3 -u benchmarks/suite/suite_long.py build/res/long --division 1/2/4 \
    --settings build/res/baseline/connections/settings.json
```

- **After the step `connections`,** which finds these settings, for the same division. To
  try it before, add `--try`, take the trial's settings
  (`build/res/baseline/try-connections/settings.json`) and another folder: a minute of
  load for each server.
- **About 75 minutes** on a quiet computer, 24 for each server and a little. A server with
  a doubt runs a second time at the end, so it can be twice that. Ctrl+C and the same
  command go on here too, with the run that was broken off from its beginning.
- **It needs about 10 GB of free disk** with one server processor and says so when there
  is less. The next start of any part of the suite gives that room back.
- **The result** is `build/res/long/page.txt`, a sentence or more for each server at its
  top. "IN BOTH RUNS" is a finding; "once in two runs" may be chance.

## A trace

This is not part of the command either. It shows where one server spends its time:

```sh
python3 benchmarks/suite/suite_trace.py vtr --division 1/2/4
```

`tokio` and `aspnet` take the place of `vtr`. Most of the time was the kernel's in the
first traces, and the page divides that by system call when it has the numbers of the
kernel's events. Those are not for everybody. So the owner gives this once, in the folder
of the repository, and again after an update of the kernel; it changes nothing on the
computer:

```sh
sudo sh -c 'uname -rv; grep -H . /sys/kernel/tracing/events/syscalls/sys_*/id' > build/syscall-events.txt
```

Without the file the page says so and has the rest. While the calls are watched, each
program on the computer pays about 0.05 µs more for each of its own.

## How to read the page

`build/res/baseline/measure/page.txt`, from the top:

1. **Who answers more,** by HTTP/1.1 at full load, each two servers in a sentence. "No
   difference shown" comes with the difference that would probably have shown. "No
   verdict" has its reason, and is not "equal".
2. **Requests a second at full load.** "NOT FULL" beside a number: something held the
   server up before its processor was used, so it is no limit of the server.
3. **Times at one rate for all servers.** Compare the servers' times here. `< 1.74 ms` is
   mostly the load tool's own delay: the server was faster than that, nobody can say by
   how much, and it decides nothing between two servers.
4. **Times at 25, 50 and 75 % of the server's processors,** by each of the ways. The rates
   differ, so these say how one server's times grow, not which server is faster.
5. **Which differences are the servers' own,** line by line, and what else was not alike.
6. **Versions, settings,** who judged that Tokio's and ASP.NET Core's servers are fair (an
   AI, not those projects), and the commit.

One server processor says nothing of many. Another processor and another system stand
between your numbers and the PC's: compare which server leads, and by how much.

Claude's proposal for the result: the folder stays in `build/`, which git ignores, and
`page.txt` is committed word for word, with the date and the processor and without the
computer's name.
