# A name and the neighbors on every network: the page before the first file

Draft for a reader (12m's G, slice 7 of decision 0261), 2026-12-26. Nothing of it is
built. "Tried" is what I ran in network namespaces without a way out, with Python sockets
and this PC's own avahi 0.8; "read" is from the documentation or the code; "to try" is
what I expect. Section numbers alone are RFC 6762's.

## 1. The program

**A web server that is found.** On Linux and Windows, one option more:

```cpp
int main() try {
  porch_lamp lamp;
  net::run([&](auto& net) {
    return web::serve<porch_api>(net, lamp, web::from_everywhere{}, web::found_as{"lamp"});
  });
} catch (const vtr::failure& e) {
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
```

It prints `serving on http://lamp.local:8080/` once the name is its own, and a phone's
list of web servers shows "lamp". `http://lamp.local` with no number needs
`web::port{80}`, which Linux gives only to root unless it is told otherwise. The server
answers to the name that it got, also when that is `lamp-2.local`.
`found_as` without `from_everywhere` does not compile: neighbors would find a server that
refuses them.

**A name beside any program, and the neighbors.** The same source on Linux, on Windows, on
a `net::machine` and in a test:

```cpp
constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 80};

template <net::network Network>
task<void> be_found(Network& net) {
  net::machine_name name(net, {.hostname = "coffee"}, page);
  net::service_browser printers(name, "_ipp._tcp");
  co_await exec::when_any(name.run(), printers.run(), show(printers));
}
```

```cpp
net::run([](auto& net) { return be_found(net); });       // Linux, Windows
net::run(machine, [](auto& on) { return be_found(on); }); // no OS: a net::machine

net::testing::made_up_network net;                       // a test
net::testing::neighbor printer(net, "printer", {.instance = "Laser", .type = "_ipp._tcp"});
net::run(net, [](auto& on) { return be_found_for(on, 5_s); });
assert(printer.finds("coffee.local"));
```

The calls are those of decision 0248. What goes: the loop, the seed, the stack.
`machine_name(stack, loop, {.seed = ...})` stays for who has a bare stack.

**When it goes wrong.** A name is a convenience, so nothing here ends the program: `now()`
says it, `wait_for_name` waits, and `web::serve` prints it once and goes on serving.

| | `now().trouble` | What `web::serve` prints |
|---|---|---|
| the name is taken | `taken`, then `none` with "lamp-2" | `serving on http://lamp-2.local:8080/ (another machine is called lamp)` |
| port 5353 not to be had | `port_taken` (new) | `no name lamp.local: another program keeps UDP port 5353 to itself. Open http://192.168.1.5:8080/` |
| no network yet | `no_address` | `lamp.local waits for a network`, and the URL when it is there |
| no interface that has multicast (a VPN alone) | `no_neighbors` (new) | `no name lamp.local: this computer is in no network with neighbors` |
| a name that is none | throws `invalid_argument`, before it serves | |

Two that a program cannot see, and the guide says: a guest network that keeps its devices
apart, and a firewall. On Windows the question "allow this program?" comes with the web
server's first listener already; who says no is found by nobody.

`find` works in every row but the third and fourth: it asks from a port of its own.
Today's class throws `address_in_use` from its constructor instead. I would change that,
since a holder of the port may leave: `run` tries again every ten seconds.

## 2. How a network offers a group

**Nothing goes into the concept `net::network`.** A group cannot be a third argument of
`bind`, because the question is not only "which group" but "on which link", and links come
and go. It is an ability, one call that some networks have, made as `resolver()` is: anew
for who asks, and a program that does not ask has no byte of it.

```cpp
// vtr/net/neighborhood.hpp, in `network`
struct link {
  std::uint32_t id = 0;       // for join; not used again while the program runs
  std::uint32_t returns = 0;  // grows each time the link was away and came back
  io::ipv4_address address{}; std::uint8_t prefix = 0;
  /* and up to four IPv6 addresses with their prefixes, those in use */
};

template <class N>
concept has_neighborhood = network<N> && requires(N& net) {
  { net.neighborhood() } -> neighborhood;       // throws when the system refuses
};
// What such an object has:
//   links(out)      the links with neighbors on them now: up, with multicast, with an address;
//                   no loopback, no tunnel
//   changed(stop)   until that may be different; true, or false when stopped
//   join(id, port)  an io::datagram_socket that shares the port, hears both groups of mDNS on
//                   that link alone, and sends there with TTL 255
//   is_own(address) whether this computer has it, on any link
//   hears_itself    static: whether what is sent comes back (systems yes, our stack no)
```

- **Every network has to have:** what it has now. `find` over IPv4 alone would work with
  `bind`, but not with two links, so it goes through the neighborhood too.
- **Some have:** `neighborhood()`. `system_network` on both systems, `net::machine` (one
  link), `made_up_network` (as many as the test adds).
- **What nobody pays for:** no field in `system_network`, no netlink socket and no
  watch before the call; the code lies in a source file of its own. Shown by a footprint
  test on `whos_there` (net-linux) and the fridge.
- **`returns`** is what `net::machine` owes its name (12m, slice 5's defect): a cable that
  went and came with the same address is another number, also when both fell between two
  looks. `cable_in()` then has no caller left but a bare stack.
- **Alternatives:** options for `bind` (`{.group, .link, .shared}`), with the links read
  elsewhere: smaller, and each caller would join and leave by hand. Or
  the interface with the default route alone, as `web::mdns` does: a laptop with a cable
  and wireless would be found on one of them, and 14 has a SHOULD for all.

**Where things go.** The concept and its contract test in `network`; `machine_name` and
`service_browser` in a new component `neighbors` (no stack, so a Linux program does not
get ours); `net-config` keeps the two headers for a bare stack, over the same class. One
`mdns::responder` for each link, taken from the pool when the link comes, and one label
for all: a conflict on any link renames on all (14).

## 3. The five tables

**Strangers.** What may each cause, at the most?

| Who | May cause | Bound |
|---|---|---|
| anybody on the link who defends the name | another name, "lamp-2" | one rename a second (8.1), counted; no name is given up without a probe |
| who sends goodbyes for our records | that we announce again | once a second for each record (6) |
| who announces ten thousand printers | a full table | `most`, 32; the rest counted in `left_out` |
| who names somebody else as the asker | an answer to a third party | unicast only on the link (11) |
| another program of this computer | see section 4 | its records of our address are never a conflict |
| who is outside | nothing | the group does not leave the link; unicast from outside is dropped |

**Waits.** Who ends each?

| Wait | Ends |
|---|---|
| `run`, on a link: the next message or timer | `stop`; the link goes |
| `run`, for a link | `changed`; `stop` |
| `run`, for a port that another keeps | ten seconds; `stop` |
| the goodbye at the end | the sends end by themselves; one second at most, then without |
| `wait_for_name`, `next`, `find` | `stop`, the limit, or the end of `run` (`find` does not need it) |
| `web::serve` at its end | the goodbye goes first, while requests still get their answers |

**Shared.** Who else uses it at that moment?

| What | With whom |
|---|---|
| UDP port 5353 | avahi or resolved, the browser, a second program or thread of ours: section 4 |
| the groups | each socket joins for itself, so no other's end takes ours away |
| the computer's own name and addresses | the system's responder: section 4 |
| the label, the seeds | all links of one `machine_name`; one loop, no locks |
| Ctrl-C | `web::serve` has it already; a program that is killed says no goodbye, and neighbors keep its address for two minutes, its service for up to 75 |

**References.** What outlives what?

| | |
|---|---|
| the network outlives the name, the name its browsers | as today, asserted |
| a responder and its socket | live as long as their link's task, which `run` waits for before it takes the block back |
| an address | must not be told after it went: the goodbye names it while the link is there, and is not sent on another link |
| a neighbor's record and the link that it came by | gone with the link (10.3), so a printer of the last network is told as gone |
| `name()` | good until the next `co_await` |

**Events against states.** What goes out, what is kept, what ends? "Again" is the same
event before the first has been dealt with.

| Event | checking | has the name | waits for a link |
|---|---|---|---|
| a link comes | asks there too | asks there; the name stays on the others | asks |
| a link goes | goes on elsewhere | nothing can be sent there; its neighbors are told as gone | stays |
| cable out and in, same address | starts anew | asks again before it says anything (10.2, MUST) | as a link that comes |
| again, within a second | `returns` grew by two: one new start, not two | the same | the same |
| another address | starts anew with it | asks with the new one, then announces with the flush bit; no old one after that | asks |
| again | only the last address is asked with | the same | the same |
| sleep and waking | starts anew | asks again (10.2 names it): the link's return tells it; else the clocks do, which differ by the sleep | asks |
| the name is defended | the next name, on all links | asks again first (9), then the next name | cannot be |
| goodbye for our records by another | nothing | announced again within its second (6.6, MUST; 10.1) | nothing |
| again | nothing | one announcement for both | nothing |
| stop | ends, no goodbye: nothing was said | goodbye on each link, then ends | ends |

## 4. What the systems run already

**Who gets what on a shared port, Linux (tried).** To the group: every socket that joined,
whoever came first, and the sender itself. By unicast: *the last one that was bound*, not
the first, as 15.1 has it. So a program of ours takes the unicast away from avahi. With
one exception: for IPv4 a socket of the IPv4 family wins over a dual-stack one. Ours is
dual-stack, so avahi and resolved keep their IPv4 unicast, and lose their IPv6 one while
we run. avahi's probes do not ask for a unicast answer (tried), so what it loses is a
question put to it alone (5.5). Whether resolved asks for one I have not found out.

**What follows for us:**

- *We never ask for a unicast answer* on a system. 8.1's SHOULD gives way to 15.1: the
  defense of a name could go to the other program, and we would take a name that is
  taken. A new option of the responder, off in an image, where the port is ours.
- *A unicast question over IPv4 may reach avahi and not us.* `partial` for 5.5 while
  another holds the port; 15.1 knows the case.
- *Exclusive holders.* `disallow-other-stacks=yes` in avahi gives us
  `address already in use` (tried). So does a socket with `SO_REUSEPORT` alone (tried);
  avahi sets both options, resolved binds alone first and then shares (read).

**One socket for each link (tried).** `IP_MULTICAST_ALL` off keeps IPv4 to the link
joined. `IPV6_MULTICAST_ALL` off does *not* keep IPv6 to it. A four-line socket filter on
the interface's number does, for both, and needs no right.

**What goes wrong with a name's defense:**

1. **The computer's own name (tried, and bad).** The computer is called coffee, avahi says
   so, and the program wants coffee too. We say all addresses (6.2, MUST), avahi leaves
   out the link-local one. avahi takes the address more for a conflict and asks again; if
   we answer that, *the computer loses its name* and becomes coffee-2. If we stay silent,
   both keep it. So: a probe from this computer that proposes nothing but this computer's
   addresses gets no defense. There is no conflict to defend against, as both mean the
   same computer.
2. **The own echo.** Today `from_self` drops all that comes from our address and port
   5353. On a system that also drops the *questions* of avahi, resolved and the browser on
   the same computer, so `http://coffee.local` would not open on the computer that serves
   it. It is the first thing that anybody tries. Instead: a list of the last eight
   messages sent (a keyed hash and the time); a message that is in it is dropped once, and
   everything else is read. Only for a network that hears itself.
3. **The second program's goodbye** (the slice-5 defect): read then, and answered by 6.6.
   The rescue waits until a second after our last announcement (6), and is still within
   the goodbye's second. The same for the records of services, which today are not looked
   at for their lifetime at all.
4. **Two programs with the same service name** ("Coffee machine", ports 8080 and 8081)
   are a true conflict on one computer. Today neither would hear of it. With 2 the second
   one becomes "Coffee machine (2)".
5. **Cable and wireless bridged together** (14): our own announcement with the other
   address comes in by the other link. It is this computer's, so no conflict, and the
   link's own address is announced again if the last time was over a second ago (10.2).

**Windows (read, partly to try).** Microsoft documents that every socket that shares the
port and joined gets what goes to the group, that who gets the unicast is indeterminate,
and that nobody can share with an exclusive one. On this PC Windows' own service, Edge and
Steam share the port at this moment. `IP_MULTICAST_LOOP` is the *receiver's* option there,
so it must stay on for 2. What its own responder answers for is not documented on the
pages I read; rule 1 covers the computer's name. To try on loopback with other port
numbers: joining, echo, sharing. *Cannot be tried here:* whether a socket that joined on
one interface hears another; if so the sender's address has to tell. Windows has no
namespace, so its end is on loopback and, with your word, one trial at home.

**Not taken:** to give the name to the system's responder (avahi and resolved by D-Bus,
`DnsServiceRegister`), as 15.4 recommends. It would end most of this section where there
is one. Many Linux systems have none, neither has an image nor a test, and it would be
three more protocols. It can come later below the same calls.

## The three tests first

Each on the made-up network, then in a namespace.

1. Two programs of one computer are both called coffee, and one ends: a neighbor finds
   coffee a minute later. In the namespace with avahi there first, and once with the
   computer itself called coffee: it keeps its name.
2. Two links, and the first goes: a neighbor on each finds the right address, after the
   change the other one asks again, and nobody is given the old address; then twice within
   a second.
3. Port 5353 kept by another: `find` answers, the name says why there is none, `run` ends
   within a second of its stop.

And one that section 4 adds: the same computer finds its own `coffee.local`.

## What will be `partial`, as far as I see

- 5.5 over IPv4 beside another responder (above).
- 9, step 3: the name found after a conflict is kept for the run, not on disk.
- Neighbors with IPv6 alone: `service_news` and `find` have an IPv4 address only. Asking
  for AAAA changes both types; I would do it last, if the batch has room.

## Questions

1. Is `neighborhood()` as an ability right, with nothing in the concept?
2. The new component `neighbors`, or everything in `net-config`, with our stack linked
   into programs of Linux and Windows as headers?
3. `now()` says `port_taken` and `run` tries again, where 0248's class throws. I would do
   it for the bare stack too, so that one class has one behavior.
