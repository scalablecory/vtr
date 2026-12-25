# pci tests

The evidence behind the Verification summary in `../README.md`. All four sources build
into `pci_test`.

## topology_test.cpp

`tests/topology_test.cpp`: assignment over `sim_config` (which routes by the bus numbers
programmed, so a wrong subordinate hides devices), checked by an oracle (inside the
window above, aligned, disjoint, registers as recorded): depth-first numbering, stale
firmware numbers, window alignment to the largest BAR, 64-bit prefetchable above 4 GiB
and its fallback behind a 32-bit window, 8 GiB BARs, I/O windows and their absence,
BARs and windows that do not fit, empty bridges, functions reading all ones, capacity
and bus-number overflow, device 0 only below root ports, multifunction, the INTx
swizzle, host windows to resources. Restore after reset: without waiting, and a level at a
time behind a switch with slow devices, a late link, a device and a port that never
answer, and a conventional bridge, each with its bound.

## pcie_test.cpp

`tests/pcie_test.cpp`: extended capability walks (loops, bad pointers, no extended
space), BAR masks with holes, MSI and its refusals, MSI-X, write-1-to-clear neighbours,
link state, error reporting and clearing (an error arriving between read and clear is
kept), root ports with and without AER, and the reset stepper's every outcome (done, timed
out, a vendor ID of 0, no device, link down, no link reporting, conventional bus, blocking
form), each with its bound.

## pci_test.cpp

`tests/pci_test.cpp`: ECAM addressing, the read-only scan (vendor IDs that mean no
function or not ready, a bus two bridges name), BAR sizing, host bridge windows.

## pci_host_test.cpp

`tests/pci_host_test.cpp`: `host::all` and `first` against `enumerate` on one tree, in the
order of the bus numbers, and on bridges that name one bus or their own; `open` with its
three errors, what it leaves on and off, a BAR cut to what the driver wants, accesses past
it, and a device whose BAR reads 0 with and without its address of before, a 64-bit one
and that of its vector table included; `send_interrupts` by MSI-X (one vector's entry, the
others untouched) and by MSI where there is no MSI-X or its table is out of reach, and by
neither. `sim_slots` and `sim_pc` are tested by their users (`nvme_drive_test`,
`e1000_card_test`, `xhci_controller_test`).

## Mutations

`mutations.json` holds the vendor ID checks of the read-only scan and of the reset, the
MSI mask register's offset, a bridge whose own BAR got no address, error reporting without
AER and the restore by levels, all killed. The runs from when enumeration, the capability
walks and the rest of the reset stepper were written were not recorded.
