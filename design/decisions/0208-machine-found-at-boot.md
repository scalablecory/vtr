# 0208: One image for Hyper-V and KVM: the machine is found at boot, once

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13g
- Governs: `examples/hello-web/`, `platforms/hyperv-x86_64/`, `platforms/web-host/`

## Context

The owner's direction (2026-12-22): "hello-web needs to support Hyper-V to the same degree it
supports KVM/QEMU. this means display log." hello-web is one source file, `hello.cpp`, over
`web::run`; the UEFI host behind it took the CPU's TSC-deadline timer and x2APIC, and
virtio-net. A Generation 2 VM promises neither the timer nor the device. It has the
hypervisor's clock, timer and interrupt controller (decision 0200) and NetVSC on the VMBus
(decision 0202).

Decision 0207 chose the network device of the web app's image at boot. That image takes the
clock and timer from Hyper-V alone, and powers off where they are missing.

## Alternatives

- a. **An image for Hyper-V alone**, as the web app's is. Smaller, and of no use on KVM.
- b. **The KVM image learns Hyper-V.** One image fewer, and every user of `web::run` on UEFI
  pays for drivers that it did not ask for.
- c. **A second image of the same source that finds its machine at boot**, beside a KVM image
  that stays as it is.

For how the second image gets its machine:

- d. **Macros in the host's files.** The host would name Hyper-V, and each reader of it would
  read both.
- e. **A build-time replacement of the two files that name the machine**, by the order of the
  include directories.

For a hypervisor that offers some of Hyper-V's parts and not others:

- f. **Refuse to start.** A KVM machine that turned on one enlightenment would then not boot an
  image that runs well without any.
- g. **Mix**: the clock from one, the timer from the other. Each mixture is a machine that no
  test boots.
- h. **All of Hyper-V's parts or none.**

## Decision

- **1. `hello_web_hyperv` is a build of its own of an unchanged `hello.cpp` (c).** `hello_web`
  stays the KVM image: the same bytes and the same symbols, and none of Hyper-V's.
- **2. The clock, the timer and the interrupts are one choice, made once, before anything reads
  the time.** They come from Hyper-V when it offers every part the image needs: hypercalls, the
  reference clock and its page, the processor's index, the interrupt controller and its timers.
- **3. If it offers only some, none is taken (h).** What was already enabled is disabled again,
  the console names the missing part, and the CPU's own clock and timer serve. Without those
  either, the image panics and says that neither is there.
- **4. The network device is the second choice,** in decision 0207's order: an adapter offered
  on the VMBus, else virtio-net on PCI. Hyper-V's timer with virtio-net is thereby a machine
  too, and it is the one that the tests on QEMU boot. With no device the image powers off with
  a failure status.
- **5. A packet and a timer cost no branch for either choice.** The clock is read through a
  `clock_ref`, which every web host reads it through. The run loop is a template: one for
  NetVSC, one for virtio-net on each of the two timers.
- **6. The host names no Hyper-V (e).** `platforms/web-host/hyperv/found/include` comes before
  the host's own include directory and holds its own `machine.hpp` and `route_nic.hpp`. What
  the host gained for that is a name for the machine's clock and two optional members of a NIC
  type, attach and run; a NIC without them compiles to what it did.
- **7. The adapter's code is shared with the web app's image:** the adapter, its start at boot,
  the watch on its link and the reset after a minute (decision 0207 items 3 and 5) are in
  `platforms/web-host/hyperv/include`.

## Consequences

- `hello_web_hyperv.efi` is 1,944,064 bytes and `hello_web.efi` 1,801,216: finding the machine
  costs 142,848 bytes. A prototype for Hyper-V alone was 98,304 bytes over the `hello_web.efi`
  it was compared with (1,789,440), so KVM's half is about 45,000 bytes on a VM that never
  runs it.
- A third machine needs a third file in place of `found.cpp`, not a change to the host.
- The replacement is by file name. A file of the host's that is renamed would be read from the
  host again, without an error from the include itself; `hello_web_hyperv_footprint` requires
  `choose_clock` and NetVSC, so that build fails its gate.
- When virtio-net serves, nobody listens to the VMBus any more: an adapter that is added to the
  VM later is not seen before the next boot.
- Revisit item 1 if the KVM image is ever to be the only one.

## Evidence

- Every UEFI test of hello-web's on QEMU runs on the image twice, with what a Generation 2 VM
  promises (`hello_web_hyperv*_qemu`: no x2APIC, no TSC-deadline) and on plain KVM
  (`hello_web_hyperv_on_kvm*_qemu`), the screendump of the display included. Each asserts which
  machine the console says was found.
- `hello_web_hyperv_partial_qemu`: a hypervisor with a clock and no interrupt controller;
  `hello_web_hyperv_no_adapter_qemu`: no network device.
- `hello_web_twin_hyperv` runs hello-web's twin over NetVSC on the simulated VMBus host.
- `hello_web_footprint_no_hyperv` and `hello_web_hyperv_footprint`: what each image holds.
- Not reproduced: the panic of item 3. QEMU offers the synthetic timers only with the other
  parts, and KVM without x2APIC or TSC-deadline and without Hyper-V is not a machine we boot.
