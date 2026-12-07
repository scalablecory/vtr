# Phase 12: Storage, operability, hardening

Storage is developed against QEMU's emulated devices.

- [ ] `block`, virtio-blk, `nvme` (QEMU's emulated controller), `partition`, `fat`, `exfat`.
- [ ] Power-loss and corruption fault injection for storage.
- [ ] Production operability: crash dumps, watchdogs, graceful drain, image update and
      rollback, configuration and secret provisioning.
- [ ] `web`: the high-level framework (routing, middleware, service lifecycle).
- [ ] Soak, overload-recovery and leak tests across the integrated platform.

Decisions to close: storage model; deployment and operations.
