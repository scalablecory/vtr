# 0207: The Hyper-V image: two network devices in one, chosen at boot, and a reset where it cannot go on

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `examples/web-app/`, `platforms/hyperv-x86_64/`, `platforms/web-host/`
- Shared with hello-web's image (decision 0208): items 2, 3 and 5. The adapter, its start at
  boot and the wait before a reset are in `platforms/web-host/hyperv/include`. Item 4's "not
  on Hyper-V" and "a missing enlightenment" are the web app's: hello-web's image takes the
  CPU's clock and timer there.

## Context

The M1 application becomes an image for a Generation 2 virtual machine (decisions 0200 to
0204). Two things are not settled by the drivers:

- **What it is tested on.** QEMU has the hypervisor's clock, timer, interrupts and VMBus,
  and none of its network. Hyper-V has the network, and is one PC away from every test that
  runs in ctest.
- **What it does when it cannot recover.** Most ends of the network adapter it can: the
  driver's `stop()` gets the memory back and the adapter is started again. The host may
  never answer the teardown of the channel; then the memory and the channel are the host's
  for good. And the adapter that comes back may have another MAC address than the one the
  stack, its leases and its neighbours know.

Nobody watches the console of a VM that serves. An image that stops stays stopped.

## Alternatives

For the device:

- a. **One image for each device**, as decision 0060 has it. The image that ctest boots is
  then not the one that ships, and the difference is the composition itself.
- b. **One image with both, chosen at each packet** through a sum type. It is the one way to
  change the device while it runs, which nobody needs, and costs a branch per packet.
- c. **One image with both, chosen once at boot.**

For an end it cannot recover from:

- d. **Power off with a failure status**, as an image that cannot start does.
- e. **Go on without a network.** The VM then runs and serves nobody.
- f. **Reset the machine at once.** A cause that outlasts the reset makes a fast loop: an
  early panic on Hyper-V reset the VM about eight times a second.
- g. **Reset it after a wait.**

For an adapter with another address:

- h. **Rebuild the stack for it.** The stack, its sockets and the app hold references to each
  other and are built once; taking them down in order is work of its own.
- i. **Reset the machine, as for the channel.** It costs a minute and a boot for what is no
  fault of the machine.
- j. **Give the running stack the new address.** Only the stack's configuration and the DHCP
  client hold it.

## Decision

- **1. One image with NetVSC and virtio-net (c).** This departs from decision 0060's one NIC
  for an image. The reason: the image that ships is the image that is tested, from its boot
  to its last counter, on a machine that has no Hyper-V.
- **2. The choice is made once and costs a packet nothing.** The stack calls its device
  through a function pointer, which every image pays. The receive loop and the run loop are
  templates, instantiated once for each device. There is no branch on the device after the
  boot.
- **3. The order is fixed.** An adapter that is offered is used, and waited for however often
  its start fails: falling back would hide the fault behind "no virtio-net device". With no
  VMBus, or no adapter offered on it, virtio-net is tried. The console says why.
- **4. A refusal at boot stays a failure status and power-off:** not on Hyper-V, a missing
  enlightenment, no network device at all. A reset would find the same machine.
- **5. An end the image cannot recover from resets the machine, after a wait of 60 s (g).**
  It says the cause first. The wait comes before every reset, without exception.
- **6. The test image does not reset.** It finishes with a failure status, for a test to see.
- **7. The boot disk is only read, and never needed.** Its loss, its failure and a channel
  the host keeps are said and counted; the image serves on. The flush at boot proves the
  path to the host; one that the host refuses is a line on the console.
- **8. Another adapter's address is given to the running stack (j).** `take_address` gives it
  to the DHCP client first, then to the stack. The lease belongs to the old address (RFC
  2131 identifies a client by it), so it is given up inside that call and discovery starts
  again: not INIT-REBOOT, which a server without a record of the client must leave
  unanswered (4.3.2), and with no wish for the old address, which stays allocated to the
  old identity (4.3.1). The stack then ends the IPv4 connections, which would otherwise go
  on from an address that is no longer the machine's, and tells its IPv6 neighbours. The
  IPv6 addresses stay.

## Consequences

- virtio-net costs the shipped image 40,448 of its 610,304 bytes, and 28,672 bytes of zeroed
  memory. A VM on Hyper-V never runs any of it.
- **A lasting fault is a loop of resets, one a minute.** Nothing outlives a reset, so the
  image cannot count them. This is a known hazard of the image, not an oversight.
- On Hyper-V item 8 is the common case: the host gives each adapter that is added a new
  address, unless one was set by hand. The network comes back with another lease, about 5 s
  after the adapter. It costs `hello_web_hyperv` 800 bytes of `.text`, and an image that
  calls neither function nothing.
- One core and one queue. Several cores change the bus's and the devices' share of the loop,
  not this decision.
- **Revisit item 1 when the image runs on Hyper-V as a matter of routine.** It has run on a
  real host (below). Once that is a test someone runs before each release, the shipped image
  could drop virtio-net, and only the test image keep it.
- Revisit item 5 when an image can remember across a reset (then: a growing wait, and a
  halt).

## Evidence

- On QEMU, `m1_hyperv`, `m1_hyperv_shipped` and `m1_hyperv_no_bus` run the M1 test on
  virtio-net with Hyper-V's clock, timer and interrupts; four more boots are refused by name.
- The twin `m1_sim_hyperv` runs the machine on NetVSC over the simulated host:
  `m1_sim_hyperv_host` has each end of the adapter and of the disk, and the wait.

### On a real host

Windows build 26300, a Generation 2 VM with one core on the Default Switch, 2026-12-22
(`platforms/hyperv-x86_64/tests/README.md` has the numbers):

- The image takes a lease and serves within 9 s, and answers thousands of requests. What it
  sent, 1.5 GB at a time, was compared with what it should be, byte for byte. What it
  received, half a gigabyte at a time, was counted and not compared: the number of bytes is
  right, and the stack, which checks each segment's TCP checksum itself, refused none. No
  frame was dropped on receipt, none malformed, nothing unexpected and no page withheld.
  What it received was then compared too (2026-12-23): 256 MiB of random bytes came back
  from its echo service as they were sent.
- With transfers going on, a switch disconnected for 8 s, and a VM suspended for 8 s, cost no
  connection.
- An adapter removed and another added 5 s later (2026-12-23): no reset, a lease with
  another address 4.8 s after the adapter came, and requests over HTTP/1.1, HTTP/2 and
  HTTP/3 answered 12.1 s after the last before it. Before item 8 it was 60 s, one reset and
  a boot.
- An adapter that comes back with its own address, with transfers going on, costs no
  connection.
- With two cores the image serves on one.
- A console whose reader stalls held the image from the third dump of its counters until the
  reader went on. With `serial_line.hpp` (`hal/x86_64`) every request was answered. A pipe
  without a reader holds nothing.
- Not seen: a channel that the host keeps, and a host that falls silent.
