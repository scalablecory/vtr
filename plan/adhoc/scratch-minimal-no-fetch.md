# Minimal no-fetch footprint repair

Base: `5c370a5a`. The GCC baseline has two aliases of the same 99-byte
application constructor naming the unused fetcher; no other defined symbols name
the fetcher or DNS. The application already stores no fetcher when unselected.

Proposed repair: normalize an unselected fetcher to an empty marker before forming
the concrete application type, and normalize its pointer at the Linux, simulated
and UEFI construction sites. Keep selected fetchers unchanged. Preserve the gate.

First compare hosted minimal and selected-fetch executables on GCC and Clang.
Then compare minimal and selected-fetch native images on x86-64 and AArch64,
followed by affected twins/host tests and applicable QEMU tests. Use the existing
gate as the regression oracle and add a compiling selector mutation if feasible.
Record exact costs and gaps before ticking the item. No wall-time benchmark.
