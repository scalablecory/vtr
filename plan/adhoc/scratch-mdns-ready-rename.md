# Scratch plan: the mDNS ready line reprints on a rename (removed before the report)

Item: plan/phase-12g-showcase.md (c), "The hosts' mDNS ready line is printed once, at the
first serving state".

1. UEFI print_ready (platforms/web-host/uefi/src/host.cpp) and Linux mdns_ready_line
   (host_mdns.hpp): keep the last name printed (64 bytes, the responder's label size), and
   print a fresh ready line when a serving state names another; the first stays at the
   first serving state. The same in examples/web-app/rpi_app.hpp and kernel.cpp.
2. hello_qemu_test.py --mdns-conflict waits for "ready: vtr-2.local"; RENAMED_SERVING
   dropped. hello_mdns_linux_test.py --conflict: the rival comes after the first ready
   line, and the host probes again (default route away and back), so the rename comes
   after the first serve and the fresh line is what the test waits for.
3. Mutations on each host's name comparison (examples/hello-web/tests/mutations.json).
4. footprint.py diff --symbols on hello_web (kvm-x86_64, qemu-aarch64); hello_minimal if it
   links print_ready; readme_image.py measure --build --check.
5. README's ready line; tick reworded; plan.py write; QEMU runs after the last merge of
   main; ci.sh deps.
