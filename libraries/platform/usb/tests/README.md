# usb tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/platform/usb/tests/mutations.json`);
some are killed by `dwc2_test` (`hal/dwc2`), which runs these drivers over the DWC2
register model.

## usb_test

`tests/usb_test.cpp` and `tests/recovery_test.cpp`, on linux-gcc, linux-clang and
linux-asan: descriptors and their parsers, the simulated host's transfers, root port and
hub enumeration, CDC-ECM (the shared packet contract, zero-length packets, over-long and
endless frames, halted endpoints, send deadlines, link notifications), and recovery.

The recovery cases run a composition's view (the supervisor, the notification reader, a
receive loop that stops on `closed`, a link watcher every 250 ms) in virtual time with a
bound on the loop's turns, so a spin fails them: detach, a function unplugged
mid-transfer, repeated flaps, a function that comes back with another MAC, one that lost
its address, a loss with nothing in flight, a function behind a hub after port and hub
losses, and the ECM reader's and the supervisor's periods.

## usb_hid_test

`tests/hid_test.cpp`: the boot keyboard's interface and endpoint, report parsing, the
phantom state and the POSTFail and ErrorUndefined reports, US characters, SET_PROTOCOL
and SET_IDLE, the event ring, a halted endpoint, a stalling endpoint read once per period,
a usage repeated in one report, an endpoint of more than 64 bytes.

## On QEMU

The Pi compositions (`platforms/rpi-3b` through usb-hub, `platforms/rpi-zero-2w`) on QEMU
raspi3b. Recovery is not tested on QEMU: unplugging usb-net from raspi3b (`device_del`)
makes QEMU 11.1.4's DWC2 model assert in `usb_ep_get` on a channel it still retries after
a NAK (`dwc2_work_bh`), whatever the guest does.
