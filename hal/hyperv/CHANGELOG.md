# Changelog: hyperv

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (decision 0200): discovery and privileges, the hypercall page with
  `post_message` and `signal_event`, the reference TSC page as a clock, the SynIC, and
  synthetic timers as an executor's idle source, which also boots an image without the
  x2APIC or the TSC-deadline timer.
- VMBus (decision 0201): version negotiation from 6.0 down to 4.0, offers, shared memory
  (GPADLs), channels with their rings, and channel interrupts to the owning core. New
  hazards: "A host that never answers keeps the memory it was given", "A rescinded
  channel's memory comes back after a margin, not on proof" and "A completion's
  transaction id is the host's word".
- NetVSC (decision 0202): the network adapter on VMBus as an `io::packet_device`, over
  NVSP 6.1 down to 4.0 and RNDIS, with 802.1Q tags and an MTU of up to 9000. New hazards:
  "A `netvsc` destroyed without `stop()` loses memory" and "Frames nobody receives hold
  the host's buffers".
