# pci tests

The evidence behind the Verification summary in `../README.md`. All three sources build
into `pci_test`.

## topology_test.cpp

`tests/topology_test.cpp`: assignment over `sim_config` (which routes by the bus numbers
programmed, so a wrong subordinate hides devices), checked by an oracle (inside the
window above, aligned, disjoint, registers as recorded): depth-first numbering, stale
firmware numbers, window alignment to the largest BAR, 64-bit prefetchable above 4 GiB
and its fallback behind a 32-bit window, 8 GiB BARs, I/O windows and their absence,
BARs and windows that do not fit, empty bridges, functions reading all ones, capacity
and bus-number overflow, device 0 only below root ports, multifunction, the INTx
swizzle, restore after reset, host windows to resources.

## pcie_test.cpp

`tests/pcie_test.cpp`: extended capability walks (loops, bad pointers, no extended
space), BAR masks with holes, MSI and its refusals, MSI-X, write-1-to-clear neighbours,
link state, error reporting and clearing (an error arriving between read and clear is
kept), root port AER, and the reset stepper's every outcome (done, timed out, no device,
link down, no link reporting, conventional bus, blocking form), each with its bound.

## Mutations not in mutations.json

The library's mutation runs were not recorded (the README pointed to a CHANGELOG entry
that lists none; the commit that added enumeration names one finding, the extended
capability walk's low-pointer check). There is no `mutations.json` yet.
