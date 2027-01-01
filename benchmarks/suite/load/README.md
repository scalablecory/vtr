# load: how many requests a second a web server answers, and how long they take

One program that puts a load on any server of HTTP/1.1, HTTP/2 or HTTP/3 and measures it
(phase 12r, decision 0285). It is a part of the benchmark suite and works without the rest
of it.

```sh
tools/check.py build -p linux-clang-shipped load
build/linux-clang-shipped/vtr/load/load http://localhost:8080/
build/linux-clang-shipped/vtr/load/load http://localhost:8080/ --rate 10000
build/linux-clang-shipped/vtr/load/load http://localhost:8080/ --server-cpu 25,50,75
build/linux-clang-shipped/vtr/load/load --help
```

That preset is vtr as somebody gets it who builds it alone. The development presets keep
track of each coroutine, which takes time at every step, so neither this tool nor vtr's
server is measured with them.

The first command gives the server its next request as soon as it has answered one, so it
shows how much the server can do. The second asks for 10,000 requests a second, whatever
the server does, and shows how long people wait at that load. The third finds the rates at
which the server uses 25, 50 and 75 % of its processors, and measures at each. The program
runs on Linux.

| Protocol | How to ask for it |
|---|---|
| HTTP/1.1 | an `http://` address |
| HTTP/1.1 by TLS 1.3 | an `https://` address |
| HTTP/2 by TLS 1.3 | an `https://` address and `--http2` |
| HTTP/2 without TLS (h2c) | an `http://` address and `--http2`; the server has to expect HTTP/2 there from the first byte |
| HTTP/3 (QUIC) | an `https://` address and `--http3` |

The report names the protocol. The program never takes another one than you asked for: a
server that does not speak it is told as that. Beside the tests, all of them have run
against ASP.NET Core, HTTP/2 and HTTP/3 against a server on Tokio, and HTTP/3 against
vtr's own server.

By TLS the program offers one cipher and one key exchange, `TLS_AES_128_GCM_SHA256` and
X25519, so that every server has the same work; the report names them. A server that has
been told to take others alone refuses the connection.

| Option | Meaning | Without it |
|---|---|---|
| `--connections N` | connections to the server | 64 |
| `--addresses N` | the connections go to N addresses in turn, 127.0.0.1 and those after it, on each of which the server listens | 1 |
| `--http2`, `--http3` | the requests go by HTTP/2, or by HTTP/3 | HTTP/1.1 |
| `--at-once N` | requests under way on each connection: streams of HTTP/2 or HTTP/3, at most 100, or a pipeline with HTTP/1.1, whose answers come in order | 1 |
| `--rate N` | requests a second | as many as are answered |
| `--server-cpu N` | the rate at which the server uses N percent of its processors; `25,50,75` for each | not looked for |
| `--server-processors N` | the server was given N processors: a share is of these | those that it may run on |
| `--server-pid N` | the process that does the server's work; `N,M` for several. Their children count too | the one that listens there |
| `--seconds N` | the measured time of a run | 10 |
| `--seconds-at-most N` | with `--server-cpu`: when the server's share moves by itself, more looks for the rate, and a run of up to N seconds | each run takes `--seconds` |
| `--warm-up N` | the same load for so many seconds before the first run, and up to four times as long while its last seconds still differ from those before; `0` for none | 15 |
| `--runs N` | runs; the table has their median, the lowest and the highest | 3 |
| `--threads N` | threads that make the load | a quarter of the processors that it may use |
| `--header "NAME: VALUE"` | goes with each request, as `"Authorization: Bearer abc"` for a page behind a sign-in; may be given several times | only `Host` |
| `--trust FILE` | for https: a `.pem` file with the server's own certificate, or with that of the authority that signed it; or the SHA-256 fingerprint of the server's certificate | the authorities that this system trusts |
| `--scenario NAME` | the requests of a scenario of the benchmark suite, for a server that has them (below) | the page of the address |
| `--count N` | rows that a request of `queries`, `updates` or `cached-queries` wants, 1 to 500 | 20, 20 and 100 |
| `--result FILE` | keeps all that was measured in a new file, for `benchmarks/suite/compare.py` | none |
| `--elsewhere` | the server is on another computer, and you may load it | refused |
| `--h3-to-machine` | with `--http3` on Windows: the server is a machine on Hyper-V's Default Switch, named by its IPv4 address, and Windows may ask about its firewall | refused |
| `--built-elsewhere` | a server of the benchmark suite is measured though it was built from other sources than those that are there now; with `--scenario` also one of which nobody knows its sources, as one that `benchmarks/suite/servers/build.py` did not build | refused |

To keep it, or the server, on some processors, start it with `taskset -c 0-3`.

A server that you run yourself mostly has a certificate that no authority signed. Name it:

```sh
load https://localhost:8443/ --trust server.pem
load https://localhost:8443/ --trust 3F:A0:...   # as openssl x509 -fingerprint -sha256 prints it
```

vtr's hello-web makes a new certificate at each start and prints this fingerprint.

## Scenarios

A server of the benchmark suite has a shop (`benchmarks/suite/contract.md`) and
TechEmpower's tests (`benchmarks/suite/techempower.md`). `--scenario` asks for these, with
the address alone and no path:

```sh
load http://localhost:8080 --scenario browse
load http://localhost:8080 --scenario queries --count 20
```

For the shop, `benchmarks/suite/database.py` runs the databases on this computer, and the
server is started with the words that it prints. The program asks them too, before and
after each run, so without them there is no run.

`browse` is the shop as people use it, `browse-login` the same with a sign-in in every
1,000 requests, and each call of the shop is a scenario of its own, as is each of
TechEmpower's tests: `--help` lists them.

- **The program knows the right answer to each request** beforehand, from the data that
  `benchmarks/suite/database.py` puts there, and compares every byte that can be known.
  What cannot is held to what it can be: a new order has a number that no other had, and a
  time of now, within an hour; a list has each order once, the newest first; the stock and
  a new token have their form. It asks for each call once before the load, and says which
  one is wrong.
- **The database has to have the work.** After each run its new orders, their lines,
  totals, prices and customers, the stock and the sessions are compared with the right
  answers. A server that answers well and stores nothing is told as that, above its
  numbers, and the program ends with 1. So is a run during which another program changed
  the shop.
- **The table has a line for each call**, over all runs: its requests a second and its
  times. A price list and an order are not the same work, so P50 of all is the time of
  neither.
- **The requests are the same at each start**, drawn from fixed numbers, so two servers
  get the same ones. Which thread asks for them depends on `--threads`.
- **An order, a sign-in and a sign-out** do something each time. The program never sends
  one twice, but when the server said that it had not begun with it: one whose connection
  ends is lost. One that was the first after a pause of 100 ms or longer may have crossed
  with the server's own end of an idle connection: a few of these are told in a line of
  their own and are not held against the server. On HTTP/1.1 it goes alone on its
  connection, so with `--at-once` over 1 others wait for it. A line says so when that
  happened.
- **Of 100 requests 5 carry a session that no cache has**, and each such session is used
  once. Which is the next one is kept beside the database, so a later run goes on from
  there, two at once take different ones, and nobody has to know the number. There are
  200,000, enough for 4 million requests of the shop, and for 200,000 of `logout`;
  `database.py --sessions N` makes more. When they run out the program ends with an error
  and tells no numbers: from there on it was an easier load. The report says how many
  sessions the server put into memcached, and doubts the run when one that is new was not
  among them, when others are put there again and again, and when memcached was asked less
  often than requests with a session were answered: the server keeps them in its own
  memory then.
- **The warm-up** goes through the shop's 10,000 other sessions in turn, so that they are
  in the server's cache. With a small `--rate` it does not reach all of them: 15 seconds
  of 500 requests a second are 7,500.

## A run of many minutes

```sh
load http://localhost:8080 --scenario browse --runs 1 --seconds 1200
```

A run of 20 seconds or more has its course under the table: it is cut into 20 to 60
pieces, and ten lines say what became of the requests a second, P50 and P99, and of the
server's CPU, memory, open files and threads. With a scenario of the shop, the databases'
CPU and memory stand beside them. What a run of a minute or more has seen so far is told
while it goes on.

When the server ends, the program says so with what it held last, at the end of that
piece: up to a sixtieth of the run later, 20 seconds in 20 minutes. With Ctrl+C you end a
run of this length yourself (a second one ends the program). Either way you get the runs
before it with their numbers, and of the one that was ended its course until then, in the
report and in the file of `--result`. That file is marked as failed, and `compare.py`
gives no verdict on it.

Under the table stands the piece with the fewest answers. One with less than half of the
usual number is a doubt: the server stood still. Then what went one way is named, by a
line through the last three quarters of the run, since a server still fills its caches in
the first one:

- **The answers became slower:** the requests a second, P50 or the server's CPU for a
  request by more than 3 % over the run, or P99 by more than 10 %, and by more than three
  times what chance does to such a line. Also a step of 5 % that came only at the end.
  When the databases need more for a request too, that is said beside it: orders make
  their tables longer.
- **Its memory still grew at the end,** by more than 1 MB and 1 % of it, with how much
  that is a minute and for each request. Looked at are its lowest points, below the saw
  tooth of a garbage collector, and it has to grow in the later half of them as in the
  earlier one: one step is not named, and growth that slows down is told as that. It
  counts as a doubt from `--seconds 600` on. A server that collects its garbage only once
  in most of the run can look the same, and a longer run tells.
- **Its open files or threads still became more,** by more than four, in the same way.

What rose only near the end is told and is no doubt, since the run ended too early for it:
"Only late in the run went the server's memory where it was lowest from 80.0 MB to 95.0
MB. The run is too short to say whether that goes on: --seconds 3600 tells."

**One run does not tell whether the answers became slower by the server.** Of 100 steady
runs up to 11 show it by chance, when each piece is like the one before it. So run the
same load again: a slowdown that is the server's comes back. And when other programs had
the processors, the report says "the computer was busy" instead and has no doubt about
the server: this program's threads stood in line for more than 5 % of the time in which
they wanted a processor, or the server's did for more of it than before, though a request
cost the server no more.

What was not named may still be there, and how much of it depends on how the times vary:
"A steady change of less than this over the whole run may have gone unseen: requests a
second 4.3 %, P50 4.5 %, P99 19.8 %, the server's CPU for a request 4.5 %, the server's
memory 1.50 MB, which is 108 MB a day." A change of so much is named in four runs of five
or more. Where that would be more than half, it says that the run is too short to tell.

`browse` and `mix` take a session that no cache has for one request in 20: at 40,000
requests a second that is 2,400,000 in 20 minutes, and `benchmarks/suite/database.py
--sessions 4000000` makes them. When there are too few the run ends with that word.

## Keeping a result, and comparing two

```sh
# For each start of the one server, and in turns with it for each of the other's (A B, B A, ...),
# after `benchmarks/suite/database.py` was started anew:
load http://localhost:8080 --scenario browse --runs 5 --result a1.json
# With ten files of each, as many as were planned:
python3 benchmarks/suite/compare.py --planned 10 a*.json vs b*.json
```

The file (JSON, about 5 KB for each run) has each run's counts and its times whole, as
counts in steps of under 1 %. With them it has what a doubt would ask for: the processor,
the system and its load average before the runs, the threads of both sides and on which
processors they ran, the arguments of the server and which start of it this was, the
report, and of the program and of a server of the suite the commit, whether files had been
changed since, and the compilers. Of the shop's databases it has their versions, on which
processors they ran, when this copy was started, its size, the version of the contract,
and what earlier runs had done to it. Each run has what the server's memory and files were
at its end (of a long one the memory's median in the last quarter), and the course of a
long one is there piece by piece.

It names nobody: a `--header` is there without its value and an address without its query,
the home folder is `~`, and a server that is not on this computer is "another computer". A
password can be in any argument of a server, in any form, so nothing is guessed: kept are
the names of the options, and the numbers and addresses on this computer of those that the
suite's servers have (`--connections`, `--threads`, `--listen`, ...). For all else stands
"(not kept)", so `compare.py` cannot tell whether that was the same.

A file that is there already is never written over, and whether one can be made is tried
before the runs. One in which the server ended has the runs before that and is marked as
failed; without any answer to measure there is no file.

### Does everything work?

```sh
python3 benchmarks/suite/suite_check.py FOLDER
```

This tries each scenario with each server by each version of HTTP for a second, also at a
set rate, `me` at 25, 50 and 75 % of a processor, with many connections and with many
requests at once. A table says which work, and why the others do not. A row at a share
works when the server used that share within a tenth of it, and within 5 points
(`share_may_move()` in `steady_rate.hpp`), and one at a set rate when the rate was held.
Either is tried once more before it counts as a fault, a share with a server that was
warmed up first. Its run then takes 4 seconds, or up to 20 when the server's share moves
by itself from second to second; the page lists what each try measured, and with how many
connections when it took more than 32.

A cell of the table has one of four words (`../share_cell.py`):

- **ok:** all of it works.
- **1 of 3:** the server used the first of the three shares, and is full with it: its
  processors, or one of its threads. That is a result about the server.
- **open:** the share moves so far by itself from one second to the next that a run of 20
  seconds can hit or miss by that alone. A hit is no "ok" then either. The page has a
  command that asks a program's cell again, in another folder.
- **A number alone:** a fault, with its reason below the table.

The page always says how far each server's share moved, since much more by one server than
by the others is a finding about that server. The check ends with 0 without a fault and
with at most 5 open shares of programs. That limit is a reckoning: some 2 of 45 miss by
chance.

With `--windows` and one name in `--servers` the shares are tried at Windows' normal
priority; else all is at a low one, which can keep a server from 75 % while the computer
is used. `--normal-priority` gives it to all cells of one server, and to those of
`suite.py --try`. A request that got its answer late is no fault, and one that never got
it is, as is a cell that was asked for and never tried. It takes a quarter of an hour or
so, or less with `--servers`, `--ways` and `--rows`, and may run on a busy computer: its
numbers mean nothing. Programs that are not built from the sources that are there are
refused, with the command that builds them.

A fault that comes only now and then is looked for in one cell:

```sh
python3 benchmarks/suite/suite_check.py FOLDER --again 10 --servers tokio --rows me --ways h2
```

Each try has a new server before fresh databases. It stops at the first that does not go
right, prints the last lines of the server, its databases, the load tool and the check,
and keeps their files in a folder of their own. Else it says after ten minutes how many
tries went right, and how rare a fault can be that they missed (`../again.py`).

### Is anything left when a run ends?

```sh
python3 benchmarks/suite/suite_ends.py    # and with --windows --databases vtr-databases
```

This starts the suite with real programs, ends it during a load and during the look at the
contract in each way that there is (Ctrl+C, a closed terminal, `kill -9`, a crash of the
server or of this program), and names what is still there 10 seconds later. It also says
when something ran on processors that the shell did not have, or when the server, this
program and the databases were not apart.

### On Windows

```sh
tools/check.py build -p windows-clang load,shop
python3 benchmarks/suite/servers/build.py tokio-windows     # and aspnet-windows
python3 benchmarks/suite/suite_check.py FOLDER --windows --databases vtr-databases
```

`suite.py` has `--windows` too. Both are typed in WSL and run the servers and this program
as programs of Windows, each in a job object on its own processors, without a window, over
127.0.0.1. PostgreSQL and memcached have a machine of their own (`../machine/README.md`),
where a script (`../looks.py`) tells this program how much they compute. Every server
calls the two itself, at that machine's address. Without `--databases` such a run is
refused: a server on Windows does not reach databases in WSL.

Windows has 16,384 ports for the connections of all programs together, a browser's too.
So this program ends its connections there with a reset, which gives the port back at
once, and refuses a load for which too few are free. The check tries 10,000 connections
and not 20,000, and has one such load at a time.

### vtr's shop on Hyper-V

```sh
tools/check.py build -p windows-clang load
tools/check.py build -p kvm-x86_64 shop_hyperv
python3 benchmarks/suite/suite_check.py FOLDER --hyperv --databases vtr-databases
```

This starts vtr's shop as a machine of its own, without an operating system, and adds a
column to the table for Windows. This program runs on Windows and asks the machine over
Hyper-V's Default Switch. PostgreSQL and memcached are in a second machine there,
`vtr-databases`, which this program starts and ends (`../machine/README.md`), and vtr's
machine calls them itself.

How much the machine computes it says itself, and at set rates Hyper-V counted 2 to 8
points more (`../servers/vtr/README.md`): its shares are not to be compared with those
of a program on Linux or Windows. How much memory it uses, nobody says. Its shares are
those of `cached-queries`, not of `me` as for the programs, since the machine answers
`cached-queries` without a database. It is asked for 35 rows, which one segment holds: at
full load over HTTP/1.1 they filled 93 % of its processor, 100 rows 67 % and 1 row 55 %,
as the machine then slept until the next request reached it. The load tool has up to three
threads and 128 connections to fill the machine, since a machine on Hyper-V waits longer
for each request than a program on this computer. The machine has a core for each
processor that a server gets in the row, and is alone in having the same shares of 4
(`--rows shares,shares-four`): this shell has to have 6 cores for that, and with 8 the
load tool has three threads. Hyper-V puts the machine's cores on processors of its own
choice.

`--tool-threads N` gives this program N threads for these shares, each on a core of its
own behind those of the machine, and refuses a number for which the shell has too few
cores. `taskset -c 0-31` before the command gives it all 16 of a computer with 32 threads.
`--rows shares-eight` asks for the shares of 8 processors, and is tried by this name
alone. Without `--tool-threads` it is a fault when this program is busy before the machine
is full. With it that is a result, and the cell has the threads and the requests a second
that they got to. Below the table stands what a machine of several cores said of its
network: which channel each core has, and how many frames went over each core's.

It also says how evenly those cores computed: at each share the busiest core over the mean
of all, which core that was, how many connections it had at the second look, and the
processor time for a request (`../evenly.py`). `--result` keeps the time of each core as
`server_cores`, and as `server_did` what each did between the two looks: its connections,
passes and sleeps of its loop, interrupts and frames. Beside it stand the lowest and the
highest port of this computer that the run's TCP connections had, `first_port` and
`last_port`. By HTTP/3 the page has the range
that chance gives beside it. Each connection has a UDP port drawn at random, by which the
machine chooses its core, so of 128 connections on 8 cores the fullest core has 1.19 to
1.62 times the mean in 9 of 10 draws. A number inside that range is no fault of the
server; 1,024 connections narrow it to 1.06 to 1.21.

`--connections N`, `--count N` and `--scenario NAME` ask a machine for something else at
these shares, for a trial: other than 128 connections, 35 rows, or `cached-queries`. The
other calls are `json` and `plaintext`, for which its cores share nothing, while the rows
of `cached-queries` lie behind one lock. A trial has a folder of its own, and its title
says what was asked.

`../count_runs.py FOLDER` runs the machine at these shares on 4 and on 8 processors, and
tells what it did for one request: passes, sleeps, interrupts, frames and processor time.
Beside that it has the hypercalls and the other stops that the hypervisor counted
meanwhile. It answers whether a request costs more work on more cores, or the same work
takes longer.

For HTTP/3 this program opens UDP ports that are connected to the machine
(`--h3-to-machine`). Windows may ask about its firewall then: `--ways
http1,https,h2c,h2` leaves HTTP/3 out. The column needs the runner of
`tools/hyperv/README.md`.

`--machine COMMAND` does the same with a machine that a command starts in WSL, for a trial
without Hyper-V: `../servers/vtr/image.py shop_uefi.img` is the image in QEMU, which calls
the databases itself too. They are in WSL then, on two of this shell's processors, which
leaves the load tool two threads and not three. QEMU's own network lets one connection
wait at a port, so in a burst of new ones some of the 32 connections get no answer at
first, and Windows asks for them again a second later. Each cell of such a machine begins
with a warm-up of 2 s, so that this second is not the one that is measured.

### All servers in one command

```sh
python3 -u benchmarks/suite/suite_all.py FOLDER --division 1/2/4
```

From a fresh checkout to the page: it builds what is not there, or says what cannot be
built here and how to get it; asks each server whether it does what the contract says;
tries every row, `--try` below and then the table above; looks for each server's best
settings; and measures. A step that fails ends it, and the same command goes on there.
`--without trial,check` leaves steps out, and `--only build` takes no other. `--try` goes
through all of them with three rows and loads of a second. It also ends the search and the
measurement in the middle, as Ctrl+C does it, and lets them go on.
[What it needs and how long it takes](../../../plan/briefs/linux-baseline.md).

`benchmarks/suite/suite_contract.py FOLDER` is the contract alone: `../conformance.py` for
both programs of each server, by every version of HTTP that a curl here speaks. `suite.py
--contract FOLDER` does not ask again what stands there for the same program with the same
settings on the same processors.

The measurement alone is

```sh
python3 benchmarks/suite/suite.py FOLDER --division 1/2/4 --ways http1,https,h2c,h2,h3
```

This makes the baseline: ten starts of each server of the suite in turns, by each version
of HTTP, at full load and at 25, 50 and 75 % of the server's processors, and a page that
begins with who answers more. It first asks each server whether it does what the contract
says. The three numbers are the cores of the server, of this program and of the databases.
The same command goes on in a folder that was begun, and `--starts 1` tries everything in
some 10 minutes for each server. Two servers are judged by `compare.py`, each pair at 1 in
300, so that a page of three names a wrong difference in 1 of 100. What could not be
measured stands there with its reason.

Its requests are those of `browse`. `--rows me,db,at-once` measures others instead, each
in a folder of its own with its own page, and FOLDER/page.txt has the first lines of all.
The rows are in `../suite_rows.py`, which `suite_check.py` tries too: the shop's calls,
TechEmpower's seven tests, one connection (its P50 is the time of a lone answer), 2,000
and 20,000 connections, and 32 requests at once on each.
TechEmpower's tests go to the two programs that follow its entries, and to vtr's shop
(`../programs.py`).

`--try` goes the same way from the start to the page with loads of a second (3 with 1,000
connections or more, 12 with 10,000), one start of each server, two seconds of warm-up and
low rates that every server holds: two minutes for each row by all five ways, or three
quarters of an hour for `--rows all`. Once for each program it also warms the server up by
the rule below and looks for one rate by one way. It says whether everything works, on a
busy computer too, and its page says at the top that the numbers mean nothing.

A load in whose time nothing was answered has no rate, not a rate of 0: that start has
failed, for each server alike, and its reason says when the last answers came.

A start begins with full load by all ways at once, in pieces of 8 seconds, until three in
a row bring less than 3 % more than the best one before them (`../warming.py`). That is
the same for all servers and takes 40 seconds, for ASP.NET Core some two minutes. After 30
pieces it ends all the same, and the page says that the server was still getting faster.

Each start gets as many sessions that no cache has as the fastest of the servers will use,
the same number for all. When they run out in a run, the start has failed, with that
reason. A faster server also writes more orders; the page says how many.

A server of the shop starts with `--connections 20`, and vtr's on more than ten processors
with two for each. `--settings FILE` starts them with other arguments, and the page names
them. Such a file, with what is fastest for each server, comes from
`python3 benchmarks/suite/connections.py FOLDER --division 1/2/4` in about 75 minutes: it
tries each server with several numbers of connections to PostgreSQL, still fewer when the
fewest were the best, and two of them again in turns. For all servers the fastest number
wins, and among those within 3 % of it the one with the lowest P99. `page.txt` has the
rate, the P50 and the P99 of each start, how much starts of the same setting differed, and
what a clearly lower P99 would have cost. vtr and ASP.NET Core get a second number for
TechEmpower's tests, by the four that ask PostgreSQL; Tokio keeps the one of its entry. A
file that was made with another division, or lacks a server, is refused. Without
`--settings` the page says that these are not the servers' best settings.

`--program aspnet=FILE` takes a server that was built elsewhere, for the shop's rows, and
`--program aspnet-techempower=FILE` the one for TechEmpower's; the page says so. Copied to
their own places with the note beside them, both need no option (the page linked above).

What a row has to have: at full load, that the server was full in half of its starts or
more, else the page says NOT FULL beside the number and gives no verdict on it; at 25, 50
or 75 % of its processors, that it used within 2.5, 5 and 5 points of that in the mean of
its starts and held the rate in each, else it is not measured.

`benchmarks/suite/suite_long.py FOLDER` runs each server for 20 minutes by HTTPS, or
`--seconds` of them, and names those that became slower, stood still or ended, gave a
wrong answer or one after more than a second, or kept more and more memory, open files or
threads. It looks at the disks too (`consumed.py`): the page says by how much the tables
grew, and how much PostgreSQL's log of changes took. A fault are files that the programs
write themselves, and tables that grow though no row came. A disk with less than 3 GB left
ends the run. Whatever else the load tool doubts stands on the page as well. On Windows
the files are known by what the server wrote, as Windows counts it.

A server with a doubt runs once more at the end, on a fresh database, and the page says
whether it came in both runs. Three servers take 72 minutes, and as much again when each
has a doubt. With `--try` each runs once for a minute, to see whether it works; a doubt is
no fault then.

### Where does a server spend its time?

```sh
python3 benchmarks/suite/suite_trace.py vtr --windows --databases vtr-databases \
    --counters core
python3 benchmarks/suite/suite_trace.py vtr --rate 50% --scenario buy --way https
```

This starts fresh databases and one server, warms it up, finds the rate at which it uses
half of its processors, and collects for ten seconds under that load. A folder below
`build/suite-traces/` then has the functions with their time and, beside them, what this
program measured meanwhile (`page.txt`). It takes one to three minutes, ASP.NET Core's
five, and may run on a busy computer: where the time goes still shows, how fast the server
is does not. While somebody holds the measurement lock it refuses to start.

On Windows AMD's uProf names the functions, and `--counters` adds instructions, cycles and
misses. On Linux it is Intel's VTune where that is installed; else the kernel itself says
where each thread is (`tools/perf/sampling.py`), which needs nothing installed. With uProf
and with the kernel's samples, all that the kernel does for the server is one line.
ASP.NET Core is traced on Linux alone: uProf has no names for what .NET compiles while it
runs.

Below the functions, "THE KERNEL'S PART" says for a request what the system counted:
sleeps, page faults and io_uring's operations on Linux, reads, writes and other calls on
Windows. On Linux it then divides that part by system call, in a minute more: how often
each was made, how long it computed and waited, and what this watching cost the server.
The shares are of the time in which the calls were watched, so they have that cost in
them. Below the cost stands by how much one second differed from another before it began:
a cost that is smaller than this says nothing. For that it needs the numbers of the
kernel's events, which only an administrator may read. Without them the page says by which
command they are written down, once for each kernel.

With `--count-operations` vtr on Linux also says what it asked io_uring for, and why it
entered the kernel each time. It is then another program, `shop_counted`, which the page
names.

### How is the page kept fair?

**Who says that it is fair.** The page names each server's versions and settings, and who
judged that its own project would call it a fair implementation. `../judged.json` has what
no program can tell: for each server its `settings`, `judged` with `by`, `on` (the day)
and `says`, and `sources`, the files that this is about, as `built.sources(NAME)` of
`../built.py` counts them. When a file of the server changes, the page says that nobody
has judged it as it is. `warts` are what a reader of its numbers has to know, a line each.
vtr's libraries are not in that count: its `commit` is the one that was judged, and the
page has it beside the one that was built.

**A start of a server is one measurement**, however many runs it had: the runs of one
start are more alike than two starts are. So `compare.py` gives no verdict on two files.
It wants five starts of each server or more, or six for a page of three servers, each with
a database of its own, measured in turns, as many of each; the files know their times and
it looks. When a start failed, leave out its partner too, or repeat it at once. What the
computer became slower or faster by from the first start to the last, as a straight line,
is taken out. It names a difference when hardly another way to deal the starts out to two
sides makes any line of the page as clear, 1 in 100 at most. So of 100 pages about two
equal servers one names a difference, however many lines a page has.

**Choose the number of starts first.** Who looks after each and goes on until something
shows finds a difference between two equal servers on 7 of 100 pages. `--planned` has the
page say when there are more or fewer. How many it takes depends on how much the starts of
one server differ (the standard deviation, in percent of their mean). So many of each show
a true 5 % in 4 of 5 comparisons, also when the computer drifts by 5 % meanwhile:

| One server's starts differ by | The main line | One of 17 others |
|---|---|---|
| 1 % | 5 | 6 |
| 1.5 % | 5 | 7 |
| 2 % | 7 | 10 |
| 2.5 % | 8 | 14 |
| 3 % | 12 | 17 |

(Made-up starts, 200 comparisons for each number: `tests/compare_odds_test.py 200`.) The
main line is the requests a second of `browse`, or of `db` among TechEmpower's tests,
without a rate: it was named before the first measurement, and is judged apart from the
others with a 1 in 100 of its own. Where no difference shows, the page says which one
would probably have shown. When the starts of one server differ three times as much as the
other's, two equal ones are told apart on 3 to 7 of 100 pages, and the page says that. Ten
is the number to begin with. On a computer that others use at the same time none can be
small: with 13 programs for 4 processors, 16 starts of the server on Tokio differed by 36
% in requests a second and by 27 % in P50 (`browse`, 32 connections, 2026-12-29).

There is no verdict either, and the program ends with 1, for two loads that are not the
same, for a server with a wrong answer or whose database does not have the work, when the
databases or this program were full and not the server, and when the computer, the
processors of a side or the tool's threads were others. What else was
not alike stands beside each difference that it may explain: compiler flags, changed
files, the server's arguments, the load of the computer, the tool's own doubts. A
percentile with fewer than ten requests beyond it is not compared, which is a P99 of under
1,000 requests a run. Of a time that some requests had not reached when the run was over,
it says "at least so much longer", or nothing.

## What the numbers mean

- **Requests a second** are right answers. An answer is right when it has the status and
  the content of the first one, which the program asks for before the load. When the first
  two answers differ, the page changes by itself, and only the status of the others is
  checked. When most answers have the right status and length with other bytes, as those
  of a page with a clock, these two are checked, and the program says so.
- **A time begins** when the request is due with `--rate`, and without it when its place
  on the connection is free. One that waits until the server takes another stream has that
  wait in its time, and one that never got a stream has a line.
- **What went wrong** is under the table, a line for each kind, and counted on each run's
  line: another status, another content, an answer that breaks the protocol's rules,
  requests lost with their connection, requests of HTTP/2 and HTTP/3 that the server ended
  without a whole answer while the connection went on (with its last reason), and requests
  dropped, for which the server ended the connection without a word. A dropped one is sent
  again, and so is one that the server refused before it had begun with it. When the
  server said before that it ends the connection, a line says that this is ordinary. A
  request that went out several times is one request, and its line says how often it was
  in all. The number on a run's line counts each request once.
- **A server that refuses one request after another** is asked more slowly: from the third
  on without an answer the connection rests, 1 ms at first and at most 100 ms, until an
  answer comes. That is in the requests' times.
- **When a connection ends with an error** a line says who ended it: the server
  (`INTERNAL_ERROR`, `H3_EXCESSIVE_LOAD`), or this program, since the server broke the
  rule that the line names. The requests that went out again count as wrong.
- **A server of HTTP/2 that ends a connection** first says so (GOAWAY). New requests then
  go to a new connection at once, and the old one stays until its answers are there.
- **After an idle time of 100 ms or longer** nobody can tell of one request whether the
  server dropped it or ended the idle connection at that very moment. The second is rare.
  So when more than one in a hundred such requests went that way they count as dropped,
  and when fewer did a line says what is known.
- **New connections** that were made in the measured time have a line with their number,
  with https each a TLS handshake. A server that ends its connections often does that work
  beside its answers, and people wait for it: compare it with one that keeps them only
  when that is what you want to know.
- **Connections that never had an answer** while others did have a line: the server takes
  no more at a time, and `--connections` with the number in the line would do.
- **A server that takes no connection** has a line with how often, and why the last time.
  A server of HTTP/3 without room says `CONNECTION_REFUSED`. One that is silent before the
  load begins is told with the datagrams that it did not answer.
- **The load begins when all connections are open.** They open 64 at a time on each thread,
  and what the server refuses is asked for again, so that the numbers are of a server with
  that many connections and not of one that is still taking them. When 3 seconds brought
  none more, or 30 not all, the load begins without the others, and a line has their
  number. `suite.py` counts such a start as failed.
- **With HTTP/3 lost datagrams cost time**, and no request. They get lost on one computer
  too, since the system keeps only so many for a socket whose program has not read them
  yet. A line says how many of those for the server went that way in the measured time,
  when it runs on this Linux system: many at once are much for a small receive buffer, and
  that alone can make a time of 10 ms. Those that this program lost are counted apart, and
  the run is marked: the server can do more than its numbers say.
- An answer that gives no length and is cut short looks like a shorter page. It counts as
  one with another content, but not where the page changes by itself.
- **A server of HTTP/2 says how many requests it takes at once** on a connection,
  often 100. The program refuses a larger `--at-once` and names the server's number: the
  others would wait in the program, and count as the server's time. It asks for more than
  100 of no server, since ASP.NET Core takes no more. When the server lowers its number
  during the run, a line and the summary have the lowest one. With `--rate` that wait
  counts as the server's.
- **The program's work for a request** of HTTP/2 grows with the requests at once on a
  connection, since it looks through them: 11,000 instructions at 100.
- A connection of HTTP/2 ends after 2^30 requests, and the program makes a new one. At
  10,000 requests a second on one connection that is after 30 hours.
- **P50, P90 and P99** are the times within which 50, 90 and 99 of 100 requests had their
  whole answer, those that were refused or wrong left out. They are read off a histogram
  whose error is under 1 %. A time has everything in it that a person would wait for, a
  new connection too.
- Of an even number of runs the median is the mean of the middle two.
- **With `--rate` a time counts from the moment that the request was due**, not from when
  it was sent. A server that stands still for a second lets everybody wait who comes in
  that second; a tool that sends nothing meanwhile would see one slow request on each
  connection. All threads take from one line, so the number of threads changes no time.
- **Due a second** is what was really asked for with `--rate`. The moments are drawn at
  random, as people come, so a short run has some more or fewer than the rate. They are
  the same for each start, so two servers get the same.
- **A rate was held** when as many requests ended as were due.
- **A machine whose requests queue is at a limit**, though it holds the rate. With 128
  connections and 90,000 requests a second each may take 1.4 ms: when half of them take
  longer, they come faster than connections are free again. The search for a share does
  not take such a rate, and the report of such a run says so. That does not tell what is
  at its limit: the machine, what it waits for, its host, the way to it or this program.
  For a program the queue is not looked at, since the system says whether the program is
  full.
- **The warm-up** is for servers that become faster while they run, as .NET and Java do,
  and is the same for all. It ends when the last seconds, a third of `--warm-up`, agree
  with as many before them: in the requests a second and in their mean time, within 5 % or
  as well as they do by chance. The report says how long it took, and when it ended
  without that. A slow climb with quiet stretches in it ends the warm-up too soon: ASP.NET
  Core on one full processor became four times as fast in 100 seconds, and this rule let
  it go after 16. Such a server needs `--warm-up 120`; `suite.py` has a rule of its own.
  It is one for all runs. Each run makes new connections and is not measured
  in its first 2 seconds, or for longer when answers take longer.
- **The server's CPU** is what the program that listens on the port computed, with the
  processes that it started, of the time of the processors that it was given: those that
  it may run on, or `--server-processors`. A library can bind its threads to others, as
  MsQuic does: then the program tells both numbers and wants `--server-processors`. It
  looks at the start and after each run. How many threads the server has does not matter.
  Give two servers that you compare the same processors. A container that may use less
  than its processors is not seen: say so with `--server-processors`.
- **A machine without an operating system** says itself how long its cores computed, by
  `/counters` of `../contract.md`. The program asks so when nothing on this computer
  listens at the address and a `--scenario` is named: at the start, and at both ends of
  each run on a connection of its own. Its cores then stand where a program has threads.
  What the hypervisor computes for the machine, as to carry its packets, is not in it.
  When less than a tenth of the run lies between its two answers, or the last one comes
  after the load's end, the run has no share and the program says why. A look for a rate
  is then made again, twice at most.
- **Its busiest thread** is told of one processor, in every table. A server with one
  working thread on 4 processors is full at 25 % of them: the program says so when that
  thread is full, and answers `--server-cpu 50` with "not reached: at most 24.9 % of 4
  processors, one of its threads full, 8,028 requests a second". Of a machine it names the
  core and how busy that was: "core 0 full at 98.1 %". The numbers are those of the look
  with the largest share. That is a result about the server and not an error, and
  `suite.py` and `suite_check.py` take it so, for every server. Two looks without a set
  rate show it, and nothing is searched then.
- **The way to a machine** goes over Hyper-V's switch, and Windows works on that with one
  processor. The program on Windows reads for each run what part of the time each
  processor spent for devices. When one was full with that, and neither the machine nor
  one of this program's threads was, a share that is not reached, or that a run stayed
  under while its requests queued, says so:
  "not reached: the way to the machine was full (Windows' processor 5 spent 98 % on the
  network) at 94,055 requests a second, the machine at 78.2 % of 1 processor". That is a
  limit of this computer and says nothing of the server. A full core of the machine comes
  before it. Which device it was Windows does not say: a disk or a sound card with so much
  work would be taken for the network. When Windows does not tell these times, and for
  every server that is a program, nothing of this is said.
- **Who was full.** Without a rate, or when one was not held, somebody can do no more. The
  report names the server when it used 85 % of its processors or one thread was full; else
  the databases when they used 85 % of theirs; else this program when its threads were
  busy for 85 %; else the databases when one of their threads was full, as memcached's can
  be with half of four processors idle. In the last three cases the numbers are not the
  server's, and the report says how much of the server was idle.
- **A server that falls behind is not full** when it had used more than that a moment
  before: something held it up. The program says so, gives no numbers and ends with 1.
- What the system does for the server outside of its threads is not in its CPU: on one
  computer at most about 2 points of a hundred.
- **Work in a process that the server did not start** (a pool that runs beside it) is not
  seen. When the server's processes computed less than a microsecond for each request, the
  program gives no share and asks for `--server-pid`. A smaller part done elsewhere goes
  unnoticed.
- **The rate for a share** is read off between two short looks, one at a little more than
  the share and one at a little less. Each run's own share is in the table, and a line
  says when it is another one: off by more than a tenth of itself, and at most by 5
  points.
- **A server that only waits gets more connections.** Each connection waits for its
  answer, so when an answer takes 2 ms and 40 us of the server's work, 32 of them keep a
  processor busy for 64 % at most. When the server does not get to a share, and neither
  its processors, one of its threads nor this program is full, the program asks with four
  times the connections, up to 512, until the share is there. The summary and `--result`
  then have the number that it took, and the shares after that one begin with it. A server
  that waits with 512 too is told as "at most 31.0 % of 4 processors, with up to 512
  connections: it waited for something else", without numbers and with exit status 1.
  `suite.py` measures each share with the number that its rate was found with.
- **A machine is looked at for longer** before the program says that one of its several
  cores is full, or that it waited: for four times the length, with as many connections as
  gave the most requests. That look then stands for all shorter ones, and the search
  begins again with it. "At most" is still the largest share of all looks. The reason
  names what else was near its limit, as in "core 0 at
  89.6 %, the load tool at 68.1 %, Windows' processor 5 at 86.0 % for devices"; the last
  only where Windows tells it.
- **What a machine is said not to reach rests on every look at it.** When one of them has
  no figures, an answer that never came, a connection that did not open or that ended with
  an error, or a wrong answer, the share has that as its reason, and the exit status is 1.
  That holds for a try too that was made again since the machine told its work too late.
  Being late is no such reason when a later try was in time.
- **Nobody was full** is said of a machine with several processors alone, when it is asked
  `cached-queries`, for which it calls no database: none of these three was at its limit
  in the longer look, the program was not busy, there are no more connections to try, and
  no look had the share.
  "not reached: nobody was full: at most 42.9 % of 4 processors, ..., with up to 512
  connections, 108,349 requests a second" is a result with exit status 0, and an open
  question: it is not known where the requests waited. When one of the three numbers is
  not known, as under KVM, it stays "it waited for something else".
- **A server that is busy without requests** gets two more looks of four times the length,
  since a small mistake in its share is a large one in the rate. Where one point of its
  CPU is still more than a tenth of the rate, a line and the summary say how much.
- **Two servers at the same share do not answer as many requests a second.** Their times
  are those at the same load of their processors, not at the same work: for that, measure
  both at one `--rate`.
- **Without `--rate` the times are those of a full server.** They grow with the number of
  connections, and say little about how long people wait.
- **After the end** the program waits for the answers that are still due, as long as they
  come: until none has come for 5 seconds, and for 30 seconds at most. They are in the
  times and not in the requests a second, and a line says how long they took when it was
  over a second (`rest_seconds` in the file). A full server with 10,000 requests under way
  needs seconds for them, and that is no fault.
- **`>` before a time:** some requests never had an answer, or none in those 30 seconds,
  so the true time is longer.
- **`<` before a time:** over half of this P50, P90 or P99 is the program's own delay: a
  request had its place and went out later. The server was faster than that, and nobody
  can say by how much. `compare.py`, `suite.py` and `connections.py` decide nothing by
  such a time. So it is with the P99 of a run in which the program itself stood still for
  1 % of the time.
- **The program says too** when it waited for a processor that another program had, and
  when a rate was not held.

The server and the program share one computer, so they take processors from each other. A
result says nothing about a server that has a computer of its own.

Untrusted input: the answers of the server, fuzzed by `load_answers_fuzz` for HTTP/1.1,
`load_http2_fuzz` for HTTP/2, `load_http3_fuzz` and `load_http3_wire_fuzz` for HTTP/3.

## Files

- `main.cpp`: what has to be so before a load is made, and the file of `--result`.
- `runs.hpp`, `runs.cpp`: the threads of a run and their common start, the warm-up, and all
  runs of a load with their table.
- `shares.hpp`, `shares.cpp`: the load at each share of `--server-cpu`: looks for its rate,
  with more connections when the server only waits, and measures there.
- `options.hpp`, `options.cpp`: the command line.
- `probe.hpp`: the first look at a server, and the right answer.
- `patience.hpp`: how long that waits, without the time in which this program stood still.
- `secure.hpp`, `secure.cpp`: connections by TLS, and what `--trust` names.
- `worker.hpp`: one thread's run, over a plain or a secure network and by either protocol.
- `link.hpp`: one of its connections, made anew when it ends, and the requests on it.
- `target.hpp`: the page that is asked for, and by which protocol.
- `http1.hpp`, `http2.hpp`, `http3.hpp`: what one connection says and hears; the first one
  describes the interface of all.
- `http3_reader.hpp`: what a server says on the streams of HTTP/3.
- `quic_way.hpp`: connections by QUIC, each with a socket of its own.
- `answers.hpp`: judges an answer, and reads those of HTTP/1.1.
- `scenario.hpp`, `scenario.cpp`: a run that is more than one page, by name: it draws each
  request and knows its right answer. `shop.cpp` has the shop of the suite's
  `contract.md`, and `web_tests.cpp` TechEmpower's tests.
- `cold.hpp`, `cold_linux.cpp`: which of the shop's sessions no run has used yet.
- `kept_work.hpp`, `kept_work.cpp`: whether the shop's databases have what was answered.
- `python.hpp`, `python_linux.cpp`: what a script of the suite answers to a question.
- `schedule.hpp`: the moments of a set rate.
- `arrivals.hpp`: the line of due requests from which all threads take.
- `histogram.hpp`: the times, and the percentiles.
- `tally.hpp`: what a run saw, and how its requests ended.
- `full_looks.hpp`: what all looks at a server have shown, and what stopped it by them.
- `share.hpp`: the search for the rate at which the server uses a share of its processors.
- `steady_rate.hpp`: that rate by many looks, and how long a run has to be, for a server
  whose share moves by itself.
- `server_process.hpp`, `server_process.cpp`, `server_process_linux.cpp`: the program that
  listens on the port with its children, what they compute, and the datagrams it lost.
- `machine_times.hpp`, `machine_times.cpp`: the same of a machine without an operating
  system, which is asked for it.
- `built.hpp`, `built_linux.cpp`: whether a server of the suite is of the sources that are
  there, by `benchmarks/suite/built.py`. It looks at the server when it has found its
  process, so one of another user goes unchecked.
- `report.hpp`, `report.cpp`: the table and the lines under it.
- `run_watch.hpp`, `run_watch.cpp`: looks at the server while others make its load, and
  ends a long run that cannot go on.
- `course.hpp`, `course.cpp`, `course_watch.hpp`: what became of a server in a long run.
- `trend.hpp`, `trend.cpp`: whether something rose all through it, and how small a rise
  would have gone unseen.
- `result.hpp`, `result.cpp`: the file of `--result`, which `benchmarks/suite/compare.py`
  reads.
- `computer.hpp`, `computer_linux.cpp`: what such a file says of the computer.
- `system.hpp`, `system_linux.cpp`: processors, open files, ports, a thread's time, what a
  UDP socket holds and lost.
- `built_windows.cpp`, `cold_windows.cpp`, `computer_windows.cpp`, `python_windows.cpp`,
  `server_process_windows.cpp`, `system_windows.cpp`: the same on Windows, where what lies
  in WSL is asked for there.
- `windows_calls.hpp`, `windows_calls.cpp`: what several of these ask of Windows and WSL.
- `tests/`: `stub_server.hpp`, `stub_http2.hpp` and `stub_http3.hpp` are servers on a
  made-up network, `plain_server.cpp` and `http3_server.cpp` on the system's sockets, all
  with a set delay. `http3_runs.hpp` makes whole runs against the third, and `running.py`
  starts the last two and the program, and knows when the computer was too busy to judge.
  `little_shop.hpp` answers the shop's calls, and `little_databases.py` stands in for its
  databases. `little_suite.py` is the real suite over programs that only wait.
- `fuzz/answers_fuzz.cpp`, `fuzz/http2_fuzz.cpp`, `fuzz/http3_fuzz.cpp`: what a server
  says is judged the same in one piece and in three.
- `fuzz/http3_wire_fuzz.cpp`: whatever a server of HTTP/3 says on which stream and in
  which order, each request ends once, with what its own stream has.

## Verification

- `load_histogram_test` (13 cases): the percentiles against a sorted list of the same
  times; the schedule's rate and spread; when a warm-up is over; which thread gets a due
  request; the reader of answers at every cut.
- `load_worker_test` (29 cases): whole runs on virtual time with exact answers: the server
  that stands still with a rate and without, a rate that is not held, the same times with
  one, two and eight threads, pipelines, wrong, broken and dropped answers, a page with a
  clock, connections that end, nobody there, a server that never answers.
- `load_http2_test` (34 cases): what a connection of HTTP/2 makes of frames written by
  hand, among them answers out of order, ended streams, a server that goes away, and more
  than 2 GB on one connection; whole runs on virtual time with a server's stream limit,
  also one that falls, with resets, and with ends, gentle and by an error; by TLS and
  without, and servers that do not speak it.
- `load_http3_test` (20 cases): whole runs of HTTP/3 on virtual time over vtr's own QUIC:
  slow answers, a stream limit, resets, ends with GOAWAY, with an error and without a
  word, lost datagrams, broken rules, a server without room, a quiet connection, the first
  look.
- `load_http3_faults_test` (20 cases): whom the report names for a fault by HTTP/3: a
  stranger's datagram, streams that the server gives late or never, requests refused once
  and for ever, an answer against the rules, a server started again, this program's own
  limits, and that no request counts twice in 12 runs with faults of every kind.
- `load_system_test` (1 case): what a full UDP socket loses is counted.
- `load_mix_test` (21 cases): whole runs of the scenarios on virtual time by all three
  protocols, against a shop that knows its customers' tokens: every answer right, orders
  alone on HTTP/1.1 and never sent twice, no cold session used again, a body that the
  server's window holds back, wrong answers counted for their call, and the first look.
- `load_words_test` (58 cases): what is typed, the first look, and every line of the
  report. `load_full_looks_test` (5 cases): what follows from made-up looks at a machine
  that does not get to a share, and which of them cannot be believed.
- `load_trend_test` (10 cases): 300 made-up runs of each kind, healthy and ill, and how
  many are named: times that vary and pause, slow leaks, saw teeth, steps, pools that
  fill.
- `load_course_test` (19 cases): made-up courses and every line on them, also of a run
  that was ended; the last piece's end for every length up to a day; and what a process
  holds.
- `load_long_run_test`: a run of 20 seconds has its course in the report and the file,
  also when the server is killed in the next one; what Ctrl+C leaves; and that a program
  which was started deaf to it goes on.
- `load_scenario_test` (14 cases): each scenario's requests, their shares, and its
  judgement of right and wrong answers, against a shop that works each answer out a second
  time.
- `load_kept_work_test` (17 cases): what the databases may hold after a run by its
  answers, at the last number that is right and the first that is not, after an earlier
  run that went wrong; how often the cache is asked and lacks a session; the file with the
  next cold session; a script's answer; and what a result tells of an address, and of runs
  that failed.
- `load_http3_program_test`: the program by HTTP/3 against `http3_server.cpp`: its times,
  the server's CPU and its lost datagrams, a server without room, an answer that came
  while the program stood still for 6 seconds, and the bound on its own work for a request
  (about 9,000 instructions and 2.7 us, as below).
- `load_secure_test` (11 cases): who is believed by which `--trust`, by HTTP/3 too, what
  the refusals say,
  the processor's own instructions for the cipher, and runs by TLS on virtual time with
  their handshakes counted on both sides.
- `load_https_test`: the program against Python's https server, which is OpenSSL.
- `load_share_test` (26 cases): the search against made-up servers whose share goes with
  the rate, grows more slowly or faster, or has a part that never ends, each with the true
  rate beside it, and one that falls behind for three looks and comes back; that it ends
  at no rate beyond its longer looks; how often more looks and a longer run still miss a
  share that moves by itself, in a thousand tries of each kind; what a
  server's processes and threads used, also when one ends while it is read, and what this
  program itself used; the listening socket, and what it lost; and of a server's arguments
  what is kept, with a password in nine forms that is not.
- `load_program_test`: the program against `plain_server.cpp`, on Linux, with 10,000
  connections too, and with a server on two addresses. By HTTP/1.1 and by HTTP/2 it counts
  the program's own instructions for a request (about 3,400 and 6,900 of GCC's build, with
  8 at once on 8 connections) and has a bound for them. For that the server answers each
  connection's 8 in one piece, and the test sees no other processes: then the counts stay
  within 2 %, also with five other programs on the same two processors. The processor time
  (1.3 and 1.5 us) has a bound only where the processor does not count.
- `load_warm_up_test`: the program against a server that becomes faster after 3 seconds;
  and that it says so when it stood still itself, with and without a rate.
- `load_shares_test` (11 cases): the whole search for a share without a server, each look
  played: how many looks a machine gets that is full or waits, of what length and with how
  many connections, and what is said after them; the connections that a program takes that
  waits; the length of a run that the looks chose; and the exit status.
- `load_server_cpu_test`: the same for the server's processors: one working thread among
  idle ones, a child that answers, and another program on this program's processor.
- `load_no_share_test`: the servers for which there is no rate for a share: a process
  apart, one that does not get to the share, one that only falls behind, another program
  on its processors, and threads that choose other processors.
- `load_machine_share_test`: the rate for a share of a made-up machine with two cores,
  whose process the program cannot see, answers that come too late, a server that says
  nothing of cores, connections that are silent in a look that is made again, and the exit
  status after wrong answers. A case of this test or of `load_server_cpu_test` that fails
  while other programs have the processors is skipped, and the test says so, with the load
  (`running_test`): that is no pass. `load_machine_times_test` (5 cases): which answers
  are believed, and what a machine did between two of them.
- `load_scenario_program_test`: `--scenario` against a small server in Python: one of
  unknown sources is refused; the sessions that are used once go on in the next run, also
  after one that was broken off, differ between two at once, or run out; and one that
  keeps nothing, or does not ask the cache, is told as that, and not for the run after it.
- `suite_test`: `suite.py` with servers that are made up: whose turn it is, what is done
  again after a stop or a failure, the page with its reasons, and which program and
  settings each row has. No real server runs.
- `suite_long_test`: `suite_long.py` with the same: which server runs again, and what the
  page says of a doubt that came in one run or in both, or on a busy computer. Each fault
  is planted once: an end, a new start, a wrong answer, a late one, memory, files, tables
  and logs that grow, a doubt that it does not know, and a full disk. `consumed.py` looks
  at real files there, and at tables that are made up.
- `suite_all_test`: `suite_all.py` with programs that are made up: which steps run with
  which words, what ends them, what is tried again, how one goes on after Ctrl+C, and what
  is told of a computer that lacks something. No program is built and no server runs.
- `suite_contract_test`: `suite_contract.py` with a `conformance.py` that is made up: what
  is asked of which program, and what `suite.py` takes from it and what it asks itself.
- `suite_check_test`: `suite_check.py` with a server and results that are made up: what a
  cell needs to work, which cells a new server gets when one ended, that each row of the
  suite is tried, and the table of each system. `share_cell_test`: which of its four words
  a cell of shares gets. `evenly_test`: the range by chance against all ways to put a few
  connections on cores and against draws of many, and the line of a machine's cores.
  `looks_test`: `looks.py` beside a program with a child that computes and ends.
  `again_test`: `--again` with tries that are made up: when it stops, and what it keeps.
- `count_runs_test`: `count_runs.py` over results and files of typeperf that are made up:
  the numbers for a request and for a frame, what it leaves out, and that a check which
  did not run has no table.
- `suite_ends_test`: however a run of `suite.py`, `suite_all.py`, `suite_check.py` or
  `suite_trace.py` ends, `kill -9` among them, nothing that it started is left, and all of
  it ran on the processors of its shell, the server, this program and the databases apart.
  The programs are made up (`little_suite.py`).
- `load_machine_test` (2 cases, Windows): the connected UDP sockets of `--h3-to-machine`
  over loopback, and which servers it refuses. `load_look_windows_test` (7 cases,
  Windows): a look at a server while the load runs computes less than a fourth of what a
  list of the computer's threads takes, and with 100 threads less than a millisecond, and
  sees a new thread's work; a process that began or ended is found by the look after the
  run; of a server with a process that is hidden nothing is told; the first look does
  not wait for the clock's pace; and Windows says of each processor how long it has worked
  for devices.
- `on_hyperv_test`: `on_hyperv.py` with a runner and an image that are made up: which
  words the image gets, which run's address counts, how a start fails, and that the
  machine is told to end.
- `databases_test`: that every measured server is given the databases' own ports, on
  which addresses these listen and whom they let in, and that a port which a machine needs
  is not changed for another. `../conformance.py` alone puts a relay of its own before
  each database, to hold answers back and to count round trips. It measures nothing: no
  number of a page passes through one. Its PostgreSQL logs each statement, and a measured
  start with such a setting is refused. It counts once each connection has used every
  statement of its kind (`../warmed.py`), by PostgreSQL's log. Also the contract's case
  about password hashes, against a server that is made up.
- `trips_test`: the round trips are counted by the order of messages (`../trips.py`), by
  the relay and by a capture of the databases' machine. A server that waits once more is
  found, and one that is stopped for a while, also in the middle of what it sends, has not
  waited. In the machine that last case is not told apart: a server there that stands
  still for longer than 0.4 s between two statements of one batch is counted once more.
- `databases_machine_test`, `databases_there_test`, `databases_place_test`: the machine that
  the databases have to themselves (`../machine/README.md`).
- `conformance_output_test`: a run of `../conformance.py` that ends without a verdict keeps
  its output and the logs of the server and the databases, also when it is killed, and one
  with a verdict keeps nothing.
- `warming_test`: the suite's rule for the warm-up, on the course that ASP.NET Core had,
  on others that climb or only vary, and at its longest time.
- `connections_test`: `connections.py` with rates that are made up: the order in which it
  tries the settings, which one it takes by the rate and the P99, what is only for some
  servers, the number for TechEmpower's tests, what its page has of each start, and when
  it notes another one's lower P99 and the price of it.
- `load_result_test`: the file of `--result` has what the report said, by `compare.py`'s
  own reading of the percentiles and of which are mostly the tool's delay, tells two
  starts of a server apart, and has no query; it writes over nothing and leaves nothing
  half done. The times that are mostly the tool's are those of `tests/played_page.cpp`,
  which makes up two runs and prints and keeps them as the program does.
- `compare_test`: `compare.py` on made-up results: when it names a difference, that it
  does so for two equal servers in 1 of 126 pages with five starts of each (2,000 pages),
  each reason for no verdict, what stands beside one, and what is wrong with a damaged
  file.
- `compare_odds_test`: its arithmetic, on made-up starts with a drift, a jump, one wild
  start or lines that move together: how often equal servers differ, that a drift hides no
  5 %, and that a difference as large as a page says is seen in about 4 of 5.
- `load_built_test`: a server of other sources, or built again since it started, is
  refused.
- Mutations: `tests/mutations.json`.

**Many connections** (2026-12-28, `plain_server.cpp` with a delay of 2 ms, `--rate 5000`,
2 threads, on 4 threads of a Ryzen 9 5950X that other programs used as well, load average
2 to 3; runs of 3 seconds): the times hardly grow with the number of connections.

| Connections | Runs | P50 | P99 | The program's own part, P99 | Its peak memory |
|---|---|---|---|---|---|
| 64 | 1 | 2.09 ms | 2.13 ms | 34.0 us | 11.4 MB |
| 10,000 | 1 | 2.10 ms | 2.15 ms | 37.1 us | 38.9 MB |
| 40,000 on 2 addresses | 2 | 2.10 ms | 2.15 and 4.16 ms | 60.9 us | 140.9 MB |

The memory was measured again on 2026-12-29, after the connections had grown: 14.7 MB with
64 and 51.0 and 52.2 MB with 10,000, at the same times. That is about 4 KB for each
connection, and by TLS about 20 KB (10,000 to Kestrel, before they grew). One of HTTP/2
takes about 8 KB without TLS and 27 KB by TLS (10,000 to a server on Tokio). One of HTTP/3
takes about 95 KB: 110 MB with 1,000, and with 10,000 949 MB to Kestrel and 1,052 to
Tokio. One with larger answers has more to read into, at most 16 KiB. One address of a
server takes about 28,000 connections, as many as Linux has ports for them; the program
says how many `--addresses` more of them need. On loopback the port of a closed connection
is free again after a second or two; to another computer it waits a minute, so runs with
thousands of connections there need a pause between them. The two figures by TLS over TCP
were taken with portable AES in the tool.

Beside `wrk` 4.1.0 (2026-12-28, `plain_server.cpp` with a delay of 2 ms, 32 connections):
in a closed loop the connections are the requests a second times the time of each, and by
that law `load`'s figures come to 32.0 to 32.5 connections. `wrk` begins a time when its
loop writes, and so leaves out what the request waited for that: about 12 us on quiet
processors, and 104 to 128 us on busy ones. The quieter the computer, the nearer the two:
P50 2.06 to 2.07 ms and 2.07 to 2.08 ms.
