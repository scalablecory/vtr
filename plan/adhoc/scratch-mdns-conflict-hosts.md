# Scratch plan: end-to-end mDNS conflict tests on UEFI and Linux (removed before the report)

Item: plan/phase-12g-showcase.md (c), "No end-to-end conflict test on UEFI (QEMU) or the
Linux host".

1. A rival responder in Python (examples/hello-web/tests/mdns_rival.py): answers queries
   for vtr.local (probes included) with an A record of its own address, by multicast, and
   legacy unicast queries by unicast; plus the twin's oracle as a check function:
   vtr-2.local resolves to the host by mDNS, the leaf (fingerprint last printed) names
   DNS:vtr-2.local alone, TLS with SNI vtr-2.local verifies by name and GET /cert serves
   its fingerprint, SNI vtr.local is refused, and vtr.local is the rival's.
2. hello_qemu_test.py --mdns-conflict (ctest hello_web_qemu_mdns_conflict, kvm-x86_64;
   qemu-aarch64 if cheap).
3. hello_mdns_linux_test.py --conflict (ctest hello_web_mdns_linux_conflict, linux-gcc):
   rival bound to a second address on eth0 (the responder drops what comes from its own).
4. Mutations on the hosts' named wiring, oracles the new tests (--only new, then branch).
5. Tick the sub-item, reworded; plan.py write.
