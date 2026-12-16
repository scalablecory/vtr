# Scratch: hello_web_qemu's kvm-x86_64 flake (removed before the report)

Item: plan/phase-12g-showcase.md, "`hello_web_qemu` on kvm-x86_64 fails about 2 runs in 8".

1. Build hello_web on kvm-x86_64; loop ~20 runs of `check.py test hello_web_qemu`, each
   failed run's log and screendump (VTR_SAVE_SCREEN_DIR) copied under its own name.
2. Read each failure: the mDNS "advertises ... added" pattern (MDNS_LOG_LINES[0] allows
   only advertises lines between it and "probing"), and the screendump compare.
3. Fix in the image, host or test; state which. A later event gets a bounded wait.
4. ~20 runs at 0 failures on kvm-x86_64; 10 on qemu-aarch64 (same test and check).
5. Tick the sub-item reworded; mutation entries for a changed oracle (`--only new`);
   footprint diff and readme measure if the image changes; ci.sh deps.
6. Maybe: tools.md "check.py test keeps a failed run's log under its own name".
