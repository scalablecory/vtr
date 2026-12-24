# 0209: On Hyper-V the clock starts from the host's time service, read once, not from the RTC

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/hyperv/`, `platforms/hyperv-x86_64/`, `platforms/web-host/`

## Context

hello-web gives a time before NTP's: the firmware's RTC, as quality `rtc`, without a
`Date` field (decision 0108, amendment A4). UEFI's `GetTime` may leave the time zone
unspecified, and the host then takes the time for UTC, as QEMU's is. The firmware of a
Generation 2 VM leaves it unspecified too, and gives the Windows host's local time. On the
host tried, NTP moved the clock by 28,559 s.

Hyper-V has a time synchronization service on the VMBus (class
`9527e630-d0ae-497b-adce-e80ab0175caf`). Nothing by Microsoft specifies its messages for a
guest. They were read from Linux (`drivers/hv/hv_util.c`, `drivers/hv/channel_mgmt.c`,
`include/linux/hyperv.h`) and from OpenVMM, which has the host's side
(`hyperv_ic_protocol`, `hyperv_ic/src/timesync.rs`), and nothing was copied.

## Alternatives

- a. **Take the RTC for UTC**, as on QEMU: hours wrong, and shown with a `Z`.
- b. **Label its zone as unknown.** `/now` answers a UTC time; it would need a kind of
  time that no client asked for, on every platform.
- c. **No time before NTP's.** Honest, and less than the image does on KVM.
- d. **The host's service, kept open**, its samples steering the clock as Linux and
  Windows guests do. A second discipline beside NTP, from a source that does not say how
  good it is.
- e. **The host's service, read once at boot**, in the place of the RTC.

## Decision

- **1. On Hyper-V the clock starts from one reading of the service (e).** The channel is
  opened after the network adapter has started, answers the negotiation, takes the first
  reading and is closed. That is what the RTC is on another machine: a start, which NTP
  corrects.
- **2. Its quality is `rtc`: not synchronized.** The reading is what the Windows host's
  clock says, which may be wrong by minutes on a PC that says nothing of it. The
  protocol's stratum and leap fields are ignored, because OpenVMM sends 0 in both whatever
  it knows.
- **3. Without the service, or without its answer in 2 s, there is no time until NTP's
  (c).** The RTC is refused on Hyper-V, and only there. The console and the event log say
  why, and `/now` answers 503 with `Retry-After`. An administrator can switch the service
  off for a VM.
- **4. A reading is of the moment that it names.** Message version 4 pairs the UTC time
  with the hypervisor's reference time, which is the image's own clock, so the delay of
  the message does not count. Version 3 has no such time and counts from its arrival.
  Older ones are not spoken.
- **5. The host is not trusted.** Lengths, counts and versions are checked against the
  packet; a time before 1970, past what the clock can hold, or of a moment to come is not
  taken; what is malformed gets no answer.

## Consequences

- `hello_web_hyperv.efi` grew by 8,192 bytes, `hello_web.efi` by none.
- A boot on a host that offers the service and never answers takes 2 s longer.
- The event log names the source: "time from the host" on Hyper-V, "time from the RTC"
  elsewhere. An image with one source has it in its texts at compile time
  (`host_events`' `Source`), so only this image looks.
- The clock takes whole seconds from its start, so up to one second of a good reading is
  lost.
- When virtio-net serves on a hypervisor that has the service, nobody polls the bus
  afterwards, and the 16 KiB shared for the reading are not used again. No known
  hypervisor has both.
- Revisit item 1 if an image must keep time on Hyper-V where no NTP server can be reached.

## Evidence

- The real host (Windows build 26300, 2026-12-22): the service is offered and the reading
  taken; `/now` gave the host's UTC as `rtc`, and NTP then moved the clock by 731 ms, of
  which up to a second is the truncation above.
- The same host, asked more than once in a boot (2026-12-24, five traced boots of up to
  eight openings). After a reading it is silent until 5.00 to 5.01 s later: a gap of 0 to
  1 s between the sessions made no difference, nor did leaving the bus and connecting
  again. Asked 7 s after a reading, or after a reset of the machine, it answers within
  0.2 ms. A channel closed after the versions and before the reading was withdrawn in 2 of
  3 boots. So one reading serves a whole boot (item 1).
- `hyperv_time_sync_test` and `hyperv_time_sync_fuzz`, on a simulated service that speaks
  either version, is silent, gives no reading, or lies; `tests/time_sync_mutations.json`.
- `hello_web_twin_hyperv` reads it as the image does; the `hello_web_hyperv*_qemu` tests
  check the refusal, as QEMU's VMBus has no such service, and
  `hello_web_hyperv_on_kvm_qemu` that the RTC still serves on KVM.
