# A name and the neighbors on every network

The page before the first file (12m's G, slice 7 of decision 0261), 2026-12-26, repaired
after its first reading. "Tried" is what I ran in network namespaces without a way out,
with Python sockets and this PC's own avahi 0.8; "read" is from the documentation or the
code; "to try" is what I expect. Section numbers alone are RFC 6762's.

## 1. The program

**A web server that is found.** On Linux and Windows, one option more:

```cpp
net::run([&](auto& net) {
  return web::serve<porch_api>(net, lamp, web::from_everywhere{}, web::found_as{"lamp"});
});
```

It prints `serving on http://lamp.local:8080/` once the name is its own, and a list of the
web servers around shows "lamp". `http://lamp.local` with no number needs `web::port{80}`,
which Linux gives only to root unless it is told otherwise. The server answers to the name
that it has, also when that is `lamp-2.local`. `found_as` without `from_everywhere` does
not compile: neighbors would find a server that refuses them.

**A name beside any program.** The same source on Linux, on Windows, on a `net::machine`
and in a test. The name is one that the computer answers to as well: *it does not rename
the computer*, which is the first line of the class's guide.

```cpp
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

task<void> show(net::service_browser& printers, io::cancel_token stop) {
  while (const auto news = co_await printers.next(stop))
    std::println("{}: {}, {}", describe(news->what), news->name, io::text(news->address));
}

template <net::network Network>
task<void> be_found(Network& net, io::cancel_token stop) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  net::service_browser printers(name, "_ipp._tcp");
  io::linked_cancel_source all(stop);
  co_await exec::when_all(all.source(), name.run(all.token()), printers.run(all.token()),
                          show(printers, all.token()));
}
```

```cpp
net::testing::made_up_network net;                       // a test
net::testing::neighbor phone(net, "phone");
net::run(net, [&](auto& on) -> task<void> {
  io::cancel_source stop;
  on.loop().spawn(be_found(on, stop.token()));
  co_await on.loop().sleep_for(3_s);
  const auto at = co_await phone.finds("coffee.local");  // while it runs
  assert(at == net.address_of("this computer"));
  stop.request_cancel();
});
```

**When it goes wrong.** A name is a convenience, so nothing here ends the program: `now()`
says it, and `web::serve` prints it once and goes on serving.

| | `now().trouble` | What `web::serve` prints |
|---|---|---|
| the name is taken | `taken`, then `none` with "lamp-2" | `serving on http://lamp-2.local:8080/ (another machine is called lamp)` |
| taken later, by one that joins | the same | the same line again, with the new name |
| every name that is tried, for a minute (9, step 5) | `all_taken` | `no name: whatever is tried, another machine says it is its own` |
| port 5353 kept by another | `port_taken` | `no name lamp.local: another program keeps UDP port 5353 to itself. Open http://192.168.1.5:8080/` |
| the system forbids it | `not_allowed` | `no name lamp.local: this system does not let the program use UDP port 5353. Open ...` |
| no network yet | `no_address` | `lamp.local waits for a network`, and the URL when it is there |
| a name that is none | throws `invalid_argument`, before it serves | |

- *The address in the line* is the IPv4 one of the first link in the system's order, and
  an IPv6 one only when there is no other.
- *Several links:* the name is had when one link has it. One that may not be used is
  counted in `now().links_without`, and does not hide the others.
- *`wait_for_name()`* ends after ten seconds if no limit is given, and `now()` says why.
  It never waits for good.
- *What a program cannot see*, and the guide says: a guest network that keeps its devices
  apart, and a firewall. On Windows the question "allow this program?" comes with the web
  server's first listener already; who says no is found by nobody.
- *On a bare stack* a taken port is thrown, as decision 0248 has it: nobody but the
  program itself can hold it there. So does `lone_service_browser`, which exists there
  alone; on a network a browser without a name is a `machine_name` that is not needed, and
  comes with the browser's slice.
- *`service_name(i)`* is one name for all links: a service renamed on one is renamed on
  all, as the computer's name is.

## 2. How a network offers a group

**Nothing goes into the concept `net::network`.** The question is not only "which group"
but "on which link", and links come and go. It is an ability that some networks have,
`net.neighborhood()`, made anew for who asks as `resolver()` is.

What such an object has (`vtr/net/neighborhood.hpp`, in `network`):

- `links(out)`: the links with neighbors on them now, each with its number, how often it
  came back, its IPv4 address and its IPv6 ones with their prefixes;
- `changed(stop)`: until that may be different;
- `join(number)`: a datagram socket for the two groups of mDNS on that link alone, which
  sends there with TTL 255. Throws `state_conflict` (`address_in_use`), `io_failure`
  (`permission_denied`);
- `hears_itself`: whether what is sent comes back (systems yes, our stack no).

A network without it gives "this network has no neighborhood()", and not a page of
templates. A program that does not ask has no field, no netlink socket and no byte of it.

**Which links.** Physical ones; the others with `{.virtual_links = true}`. The reason is
docker0: it is up, has multicast and an address, and thousands of computers have the same
172.17.0.1 there. How it is decided:

- *Linux:* an interface with a `device` in `/sys/class/net`, or a bridge, bond or VLAN
  that stands on one (its `lower_*` entries, at any depth). A container's own `eth0` is a
  virtual one, and so is every link in a namespace: there the option is needed.
- *Windows:* `HardwareInterface` of the interface's row, or an Ethernet interface with the
  default route. The second is for a PC whose card belongs to a Hyper-V switch, where
  Windows' own address lies on a virtual adapter. A VPN that makes itself look like an
  Ethernet card and takes the default route passes too: this is not reliable, and the
  option `{.only = "Ethernet"}` names one interface.

At most 16 links are used, in the system's order; more are counted. A link that gets no
memory is tried again after ten seconds, as one whose port is taken.

**Where things go.** The concept and its contract test in `network`; `machine_name` in a
new component `neighbors`; `net-config` keeps its header for a bare stack. It is one
template: the network's type comes last, and for the bare stack `net-config` gives the
specialization that it has today, to the byte, so that an image pays nothing for links
that it cannot have. One `mdns::responder` for each link, and one label for all: a
conflict on any link renames on all (14 leaves both open).

So that the two bodies do not drift apart:

- what belongs to the protocol is in `mdns`' responder and in neither body: the rescue
  after a goodbye, asking again after the cable, the rules of a conflict;
- one test suite runs over both, and names their differences: a taken port is thrown or
  is a state, and only a program on a system can be a guest;
- an image that has a name today grows by 0 bytes, or the report says by how much and for
  which repair.

## 3. The five tables

**Strangers.** What may each cause, at the most?

| Who | May cause | Bound |
|---|---|---|
| anybody on the link who defends the name | another name | one rename a second (8.1); after a minute `all_taken` is said, and the tries go on, one a second at the most |
| who sends goodbyes for our records | that we announce again, twice | once a second for each record (6) |
| who announces ten thousand printers | a full table | `most`, 32; the rest counted |
| who names somebody else as the asker | an answer to a third party | unicast only on the link (11) |
| who fakes this computer's address as the sender | that we hand over our name (section 4) | then we ask on our own whether somebody answers, and take it back after some seconds |
| another program of this computer | section 4 | |
| who is outside | nothing | the group does not leave the link, and a socket bound to the group hears nothing else |

**Waits.** Who ends each?

| Wait | Ends |
|---|---|
| `run`, on a link: the next message or timer | `stop`; the link goes |
| `run`, for a link | `changed`; `stop` |
| `run`, for a port or for memory | ten seconds; `stop` |
| the goodbye at the end | the sends end by themselves; one second at most |
| `wait_for_name`, `find` | `stop`, the limit (10 s and 3 s if none is given), the end of `run` |
| `web::serve` at its end | the goodbye goes first, while requests still get their answers |

**Shared.** Who else uses it at that moment?

| What | With whom |
|---|---|
| UDP port 5353 | avahi or resolved, the browser, a second program or thread of ours: section 4 |
| the groups | each socket joins for itself, so no other's end takes ours away |
| the computer's own name and addresses | the system's responder: section 4 |
| the names, and the list of messages sent | all links of one `machine_name`; one loop, no locks |
| Ctrl-C | `web::serve` has it already |

**References.** What outlives what?

| | |
|---|---|
| the network outlives the name, the name its browsers | asserted |
| a responder and its sockets | live as long as their link's task, which `run` waits for |
| an address | the goodbye names it while the link is there, and is sent on no other link |
| a neighbor's record and the link that it came by | gone with the link (10.3). A printer that two links know is told once, and is gone when the last of them goes |
| the records of a program that was killed | stay with the neighbors: the address for two minutes, a service for up to 75. Its successor probes, and nobody answers for them; its announcement replaces them (10.2) |
| `name()` | good until the next `co_await` |

**Events against states.** What goes out, what is kept, what ends? "Again" is the same
event before the first has been dealt with.

| Event | checking | has the name | waits for a link |
|---|---|---|---|
| a link comes | asks there too | asks there; the name stays on the others | asks |
| a link goes | goes on elsewhere | nothing can be sent there | stays |
| a link goes during a rename | the new name goes to the links that are left | the same | cannot be |
| cable out and in, same address | starts anew | asks again before it says anything (10.2, MUST) | as a link that comes |
| again, within a second | `returns` grew by two: one new start, not two | the same | the same |
| another address | starts anew with it | asks with the new one, then announces with the flush bit | asks |
| again | only the last address is asked with | the same | the same |
| sleep and waking | starts anew | asks again on every link (8, MUST; 10.2 names it): the clocks tell it, which differ by the sleep, at the next message or within five seconds. A question that comes first is not answered. The browser's lifetimes count the sleep too | asks |
| the name is defended | the next name, on all links | asks again first (9), then the next name | cannot be |
| goodbye for our records by another | nothing | announced again within its second (6.6, 10.1), and once more | nothing |
| again | nothing | one announcement for both | nothing |
| stop | ends, no goodbye: nothing was said | goodbye on each link, then ends | ends |
| stop during a rename | the goodbye for the old name has gone out already | the same | ends |

## 4. What the systems run already

**What was tried on Linux.**

| | |
|---|---|
| to the group | every socket that joined hears it, whoever came first, and the sender itself |
| by unicast, wildcard sockets | *the last one bound* gets it, not the first as 15.1 has it. For IPv4 one of the IPv4 family wins over a dual-stack one |
| two links, wildcard sockets | `IP_MULTICAST_ALL` off keeps IPv4 to the link that was joined; its IPv6 twin does not |
| **sockets bound to the group's address** | each hears its own link and family alone, and *all unicast stays with the wildcard sockets* |
| an exclusive holder (`disallow-other-stacks` in avahi), or `SO_REUSEPORT` alone | "address already in use" |

**So we bind to the group addresses**, two sockets for each link. We take nothing from the
system's own service. The price, chosen on purpose:

- 5.5's SHOULD, an answer to a question that is sent to this computer alone, is not met on
  a system. In an image, where the port is ours, it is.
- 8.1's SHOULD, probes that allow a unicast answer, is not met either: such an answer
  would go to somebody else, and we would take a name that is taken. 15.1 has the same
  advice for who is not the first.

**The computer's own name (tried).** The computer is called coffee, avahi answers for it,
and the program wants coffee too. avahi leaves out the link-local address; 6.2 wants all
of them. A neighbor asked for A and for AAAA every second, 60 times each. One run of 60 s
for each row, with a Python stand-in for the program:

| The program | A answered | AAAA answered | The computer |
|---|---|---|---|
| answers for the name too, and only keeps silent to avahi's probes | 51 | 48 | **loses its name**, becomes coffee-2 |
| is a guest: a service on that name, no address | 60 | 59 | keeps it |
| was there first, and hands over when avahi probes (once) | 60 | 59 | keeps it |

**The same with the real program** is a test that stays
(`net_linux_beside_avahi_same-first`, `_same-later` and `_other`), on two links, with a
neighbor on each. While both run it asks six times on each link for A and for AAAA, and
each time gets the addresses that whoever holds the name gives there. avahi keeps its name
and logs no conflict, the program's service is found, and after its end all is as before.
Without the rule below the first two fail. It is shorter than the runs above: some
seconds, not a minute.

So the rule: *who answers for this computer's name is one, or they say the same.*

- A responder on this computer that gives for the name **the same addresses** as we do is
  no conflict (9), and both answer (6.6). Two programs of ours are always so: both own.
- One that gives **others of this computer's addresses, or fewer**: we are its guest. We
  publish no address record, our services point at the name, and it answers. If it was
  there first we learn it while we probe. If it comes later, its probe ends our ownership
  there and then, so there is nothing left to defend.
- A guest asks for the name's records as any querier does (5.2: at 80, 85, 90 and 95 % of
  their life; the first time after a second). At a goodbye, or when nobody answers, it
  probes and takes the name. That also ends the case that both have yielded.
- Before any of this is judged, the addresses are read again: avahi may know a new one
  before our watch does. The same before 8.2's tie-break.
- From a probe for several names only the computer's is treated so. A service's name in it
  is defended.

**What else goes wrong with a name's defense:**

1. **The own echo.** Today `from_self` drops all that comes from our address and port
   5353, and with it the questions that other programs of this computer ask from there. A
   list of the messages sent takes its place: a keyed hash, the time and the link, for two
   seconds, 64 entries (one announcement is at most a dozen datagrams for each of two
   families). A message is ours when its sender is this computer, port 5353, and the list
   has it; it is then dropped once for each link.
2. **An asker on this computer gets its answer by the group**, also when it allows a
   unicast one: that would reach whoever bound last.
3. **A goodbye for our records by somebody else** (the slice-5 defect) is answered as soon
   as a second has passed since we last sent them (6, MUST NOT). That is within the
   goodbye's own second, but may be so by milliseconds, so it is sent once more a second
   later. While announcing too, and for the records of services, which are not looked at
   today.
4. **Two programs with one service name** and different ports are a true conflict on one
   computer. With 1 it is seen: "Coffee machine (2)".
5. **Cable and wireless bridged together** (14): our own message comes in by the other
   link. If that link's addresses were sent less than a second ago nothing is done, now or
   later; otherwise they are announced again.

**Windows (read, partly to try).** Every socket that shares the port and joined gets what
goes to the group; who gets the unicast is indeterminate; nobody can share with an
exclusive one, and the error is "access denied", which there means `port_taken`. A socket
cannot be bound to a group's address, so ours may get unicast that was meant for Windows'
own service: *we may take something there, and cannot prevent it.* `IP_MULTICAST_LOOP` is
the receiver's option and must stay on. On this PC Windows' service, Edge and Steam share
the port.

*Tried on this PC, on loopback alone:* one dual-stack socket joins the groups of both
families; it hears what it sends itself; several share the port; membership is each
socket's own, so one that shares the port and did not join hears nothing of the group; an
exclusive holder gives 10013 at the bind, which `iocp` reports as `address_in_use`; a send
in a family that the link has no address of gives 10049. A program is `coffee.local` there
from its first question to its end. *Not tried,* because it needs the home network: sockets
bound to every address on a real link, Windows' own responder answering beside us, whether a
socket that joined on one interface hears another.

**Not taken:** to give the name to the system's responder (avahi and resolved by D-Bus,
`DnsServiceRegister`), as 15.4 recommends. Many Linux systems have none, neither has an
image nor a test, and it would be three more protocols. It can come below the same calls.

## The first tests

Each on the made-up network, then in a namespace.

1. Two programs of one computer are both called coffee, and one ends: a neighbor's cache
   still has the name, without asking.
2. Two links, and the first goes: a neighbor on each finds the right address; after the
   change the other one asks again, and nobody is given the old address; then twice within
   a second.
3. Port 5353 kept by another: `find` answers, the name says why there is none, `run` ends
   within a second of its stop.
4. A computer finds its own `coffee.local`, asked from port 5353.
5. In the namespace with avahi, the computer itself called coffee, before and after: a
   minute of questions, and it keeps its name.

## `partial`

- 5.5 and the QU bit of 8.1 on a system (above).
- 9, step 3: a name found after a conflict is kept for the run, not on disk.
- 15.4: not one implementation for the computer.
- Neighbors with IPv6 alone are not found: `find` gives an IPv4 address.

## The order

Names and `find` on physical links: Linux, Windows, `web::found_as`, the two old defects.
Then the browser.
