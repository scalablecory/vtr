# The baseline on the Linux computer

**A draft** (2026-12-29): phase 16's item 12. It is sent when that item's conditions are
met. What is marked **[window]** waits for the first comparison on a quiet PC; what is
marked **[not tried]** has been done on the PC alone, or not at all.

You compare three servers of one small shop, on vtr, on Tokio and on ASP.NET Core: how
many requests a second each answers, and how long they take. The answer is one page of
text. The PC has made its own; yours is the second, on another computer.

## Before the day

**The owner's yes comes first.** The installs below need it for this computer, and nobody
has it yet (phase 16, "The owner's part"). All of them go into one folder,
`~/.local/opt/vtr-bench`, without root, a service or a new package source. To be rid of
them, delete the folder. It has 2.5 GB on the PC.

| What | How | For |
|---|---|---|
| PostgreSQL 16.16, memcached 1.6.24, `libpq`, `libevent` | Ubuntu 24.04's packages, each taken apart with `dpkg-deb -x FILE ~/.local/opt/vtr-bench/debs` | all three |
| Rust 1.101.0 | `rustup-init`, with `RUSTUP_HOME` and `CARGO_HOME` set to `rustup` and `cargo` in that folder, and `--no-modify-path` | Tokio |
| the crates that `servers/tokio/Cargo.lock` names | `build.py tokio` fetches them once | Tokio |
| curl 8.24.0 with HTTP/3 | one static file, to `curl-8.24.0/curl` in that folder; found there by itself | the check of HTTP/3 |
| MsQuic 2.6.0 | Microsoft's package, taken apart into `debs` too | ASP.NET Core by HTTP/3 |

The names of the files, their sources and their SHA-256 are in [the record of the PC's
installs](../done/phase-12r-benchmark-suite.md#for-the-owner-alone). Compare each sum
before you take a file apart. **[not tried]** on a second computer: a library that the
packages take from the system may be missing, and `ldd` on `postgres`, `memcached` and
`libmsquic.so.2` says which (MsQuic takes `libnuma`).

**ASP.NET Core's server cannot be built there yet.** `build.py aspnet` runs the .NET SDK
of Windows. Two ways, neither tried:

- Copy the PC's folder `build/suite/aspnet/publish/shop/release_linux-x64` (116 MB, with
  its own runtime) and name it: `--program aspnet=/that/folder/shop`. The page then says
  that it was built elsewhere. Claude's proposal, since it installs nothing.
- A .NET SDK for Linux in the same folder, which needs a yes of its own, and a few lines
  in `build.py`.

## On the day

Close what computes: browsers, builds, other sessions. From one checkout:

```sh
tools/check.py build -p linux-clang load,shop
tools/check.py build -p linux-clang-native shop                  # for TechEmpower's rows
python3 benchmarks/suite/servers/build.py tokio
python3 benchmarks/suite/servers/build.py tokio-techempower      # for them too
python3 -u benchmarks/suite/connections.py build/res/sweep --division 1/2/4
python3 -u benchmarks/suite/suite.py build/res/baseline --division 1/2/4 \
    --ways http1,https --settings build/res/sweep/settings.json
```

Before the last two, see that everything works there, on a computer that need not be
quiet:

```sh
python3 -u benchmarks/suite/suite.py build/res/try --try --rows all --division 1/2/4
```

It takes some half an hour for three servers and goes the whole way for each row with loads
of a second. Its page says that it is a trial; its numbers mean nothing. A row that says
`FAILED`, or a server that is left out, is mended before you measure.

With ASP.NET Core's server from the PC, each command of `suite.py` and `connections.py`
gets `--program aspnet=...`. With two servers alone, both get `--servers vtr,tokio`.

| Step | Time on the PC |
|---|---|
| the builds | not measured on a fresh checkout |
| `connections.py`: which number of connections suits each server | about 40 minutes, by its own reckoning **[window]** |
| `suite.py`: ten starts of each server, in turns | under two hours: 15 minutes for the checks and the search for the rates, then the starts **[window]** |

**The division** is cores for the server, the load tool and the databases, one thread of
each core. `1/2/4` takes seven cores. `lscpu` says how many there are. With four the only
one is `1/1/2` **[not tried]**; with fewer the suite refuses. The settings hold for the
division that they were found with, so give both commands the same one. To compare with
the PC's page, take the PC's division.

## When something comes between

- **You stop it** (Ctrl+C), or the terminal closes: the servers and databases end with it.
  Give the same command again. It keeps each start that was finished and makes a broken
  one again.
- **The computer is busy at the beginning:** `suite.py` waits for two minutes, says who
  computes, and ends with 2. A build just before is such a case, since the load average
  needs a minute or two to sink.
- **It becomes busy later:** each start waits for up to two minutes, then goes on, and the
  page names the programs. When the load tool had to wait for a processor in over a tenth
  of the runs, the page's first line says that its numbers say nothing. Take a new folder
  then, not the same one: what is there is not measured again.
- **A server fails in a start:** that turn is made once more at the end. When it fails
  again, the page has the reason in place of its numbers.
- **"this has to be mended first":** a program is not built from the sources that are
  there. The message has the command.

`suite.py` ends with 0 when each row has a number, 1 when one has none, 2 when it could
not begin.

## How to read the page

`build/res/baseline/page.txt`, from the top:

1. **Who answers more,** by HTTP/1.1 at full load, each two servers in a sentence. "No
   difference shown" comes with the difference that would probably have shown. "No
   verdict" has its reason, and is not "equal".
2. **"NOT with their best settings"** stands there when `--settings` was forgotten.
3. **Requests a second at full load.** "NOT FULL" beside a number: something held the
   server up before its processor was used, so it is no limit of the server, and there is
   no verdict on it. The line below says what was used.
4. **Times at one rate for all servers.** Compare the servers' times here.
5. **Times at 25, 50 and 75 % of the server's processors.** The rates differ, so these say
   how one server's times grow, not which server is faster.
6. **Which differences are the servers' own,** line by line. What else was not alike
   stands below.
7. **Versions, settings,** who judged that Tokio's and ASP.NET Core's servers are fair (an
   AI, not those projects), and the commit.

One server processor says nothing of many. Do not set your numbers beside the PC's as if
the servers had changed: another processor and another system stand between them. Compare
which server leads, and by how much.

## Where the results go

Claude's proposal: the folder stays in `build/`, which git ignores, and `page.txt` is
committed word for word, with the date and the computer's processor and without its name,
beside the PC's page. **[window]**: the PC's page is the first, and its place is chosen
with it. Traces of the same rows come after it (phase 16, item 3).

## What waits before this page is sent

- [ ] The window on the PC: the real times above, a page to point at, and what a reader of
      it did not understand.
- [ ] ASP.NET Core's server for a computer without Windows: one of the two ways, tried.
- [ ] The number of cores of the Linux computer, and the division that follows.
- [ ] The owner's yes to the installs.
- [ ] vtr by HTTP/3 on more than one core or with more than 256 connections, and the
      commands for more cores and for the 20 minutes of each server
      (`benchmarks/suite/suite_long.py`).
