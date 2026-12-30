# The baseline on the Linux computer

You compare three servers of one small shop, on vtr, on Tokio and on ASP.NET Core: how
many requests a second each answers, and how long they take. This is phase 16's item 12.
One command does it, from a fresh checkout to a page of text:

```sh
python3 -u benchmarks/suite/suite_all.py build/res/baseline --division 1/2/4
```

**In this order:**

1. Install what ["What it needs"](#what-it-needs) names. `dotnet --list-sdks` has to name
   an SDK of .NET 10 or newer; without one, see [there](#without-such-an-sdk).
2. Give the command with `--try` at its end. It builds the programs first (the table says
   how long), and then goes through the other steps in 12 minutes, with three rows and
   loads of a second. "All steps ended well" at the end says that everything works here.
   Its numbers mean nothing.
3. Give the command as it stands above, on a quiet computer.

It has five steps. One that fails ends it, says what to mend, and the same command goes on
there. `--without STEP,STEP` leaves some out, `--only build,trial,check` is what may run
while the computer is in use.

| Step | What it does | How long |
|---|---|---|
| `build` | builds what is not there, and first names what it cannot build | 12 minutes on the PC with three jobs: 8 for Tokio's two programs, 4 for vtr's two and the load tool; ASP.NET Core's two are not timed with an SDK on Linux |
| `trial` | goes the whole path for each of 20 rows, with loads of a second | about three quarters of an hour |
| `check` | tries each row by each version of HTTP | 10 to 15 minutes |
| `connections` | looks for the settings with which each server is fastest | about 40 minutes, by its own reckoning |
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
  folder. The page is in `measure-h2`, and the first four steps are not made again. Each
  way takes some two hours, so all five take ten, not four.
- **One hour:** add `--only build,measure --ways http1 --starts 5`. That is one way, with
  servers whose settings nobody looked for, and it shows only larger differences.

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
curl -sSLO https://packages.microsoft.com/config/ubuntu/24.04/packages-microsoft-prod.deb
sudo apt install ./packages-microsoft-prod.deb
sudo apt update
sudo apt install libmsquic

# apt starts both databases as services; the suite starts its own, on its own ports. Leave
# this out where something else on the computer uses them.
sudo systemctl disable --now postgresql memcached

# without sudo: apt's own Rust (1.75) is too old for Tokio's server
rustup toolchain install 1.101.0
```

These packages are in the sources (looked up on 2026-12-30); nobody has installed them this
way yet. A curl with HTTP/3 has no package and is not needed.

**Not on main yet:** the suite looks for the programs in the folder of the table below alone,
which is how the PC has them. The change that makes it use the system's is being built
(2026-12-30), and takes the table away. Until then don't start.

| What | How | For |
|---|---|---|
| PostgreSQL 16.16, memcached 1.6.24, `libpq`, `libevent` | Ubuntu 24.04's packages, each taken apart with `dpkg-deb -x FILE ~/.local/opt/vtr-bench/debs` | all three |
| Rust 1.101.0 | `rustup-init`, with `RUSTUP_HOME` and `CARGO_HOME` set to `rustup` and `cargo` in that folder, and `--no-modify-path`; the first build fetches the crates | Tokio |
| an SDK of .NET 10 or newer | the `dotnet` that is on the PATH already; the first build fetches the packages of the lock files and the runtime into `dotnet` in that folder | ASP.NET Core |
| MsQuic 2.6.0 | `libmsquic_2.6.0_amd64.deb`, named in Microsoft's index `https://packages.microsoft.com/ubuntu/24.04/prod/dists/noble/main/binary-amd64/Packages.gz`, SHA-256 `f4f035c674bc36deb43714fdfc26619b7e3c9bad886d36793ecac215d474bcf9`; taken apart into `debs` like the others | ASP.NET Core's HTTP/3; without it `build` stops and names it |
| curl 8.24.0 with HTTP/3 | one static file, to `curl-8.24.0/curl` in that folder | the check of HTTP/3 |

Their files, sources and SHA-256 are in [the record of the PC's
installs](../done/phase-12r-benchmark-suite.md#for-the-owner-alone): compare each sum
before you take a file apart. When a library of the system is missing, `build` names it.
A build may be stopped at any time and given again. Keep the folder where nothing cleans
up: cargo does not see that an unpacked crate has lost files (in Windows' folder for
temporary files it happened, and Tokio's program did not link). If Tokio's build names
missing files, delete `cargo/registry/src` in it, and cargo unpacks the crates again.

**ASP.NET Core's two programs are built here, and you are the first to try it.** The PC
builds them with Windows' SDK, and its Linux has none, so there the command was tried only
with a made-up `dotnet`. The options are the same: the program brings its own runtime, and
its packages are those of the lock files. Two things can differ:

- **The runtime** is the newest 10.0.x that the SDK knows; the PC's is 10.0.16. The page
  of results names the one that ran, under "ASP.NET Core". With another one, say so when
  you compare the pages.
- **The build** can stop where a newer SDK warns of more, or finds other packages than the
  lock files have (NU1004). Send its message, and take the way below meanwhile.

### Without such an SDK

`build` says which SDKs there are, and installs none. Then the two programs come from the
PC, with their runtime and MsQuic. With the same commit checked out on both:

```sh
# on the PC
python3 benchmarks/suite/servers/build.py aspnet
python3 benchmarks/suite/servers/build.py aspnet-techempower
tar -C build/suite -czf dotnet-shops.tar.gz aspnet/publish/shop/release_linux-x64 \
    aspnet-techempower/publish/techempower/release_linux-x64
# here
mkdir -p build/suite && tar -C build/suite -xzf dotnet-shops.tar.gz
```

A note beside each says from which sources it was built, and `build` refuses other ones.
Without them, `--servers vtr,tokio` compares two.

## When something comes between

- **You stop it** (Ctrl+C): the servers and databases end with it, and the same command
  goes on. It keeps each start that was finished and makes a broken one again.
- **You take a newer commit:** its programs are others, so take a new folder too, also
  between `--try` and the measurement. The old one is refused.
- **It became busy meanwhile:** the page names the programs. When its first line says that
  its numbers say nothing, take a new folder: what is there is not measured again.
- **A server fails in a start:** that turn is made once more at the end. When it fails
  again, the page has the reason in place of its numbers.
- **vtr by HTTP/3** has limits still. They stand on the page and in the check's table as
  what cannot be asked, and end no step.

`python3 -u benchmarks/suite/suite_long.py build/res/long --division 1/2/4 --settings
build/res/baseline/connections/settings.json` is not part of it: 20 minutes of each server
by HTTPS, for what grows or slows down. With `--try` it takes a minute of each.

## How to read the page

`build/res/baseline/measure/page.txt`, from the top:

1. **Who answers more,** by HTTP/1.1 at full load, each two servers in a sentence. "No
   difference shown" comes with the difference that would probably have shown. "No
   verdict" has its reason, and is not "equal".
2. **Requests a second at full load.** "NOT FULL" beside a number: something held the
   server up before its processor was used, so it is no limit of the server.
3. **Times at one rate for all servers.** Compare the servers' times here.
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
