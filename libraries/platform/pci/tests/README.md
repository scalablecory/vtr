# pci tests

The evidence behind the Verification summary in `../README.md`. All six sources build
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

## pci_kind_test.cpp

`tests/pci_kind_test.cpp`: which kind fits which name, and the text of each; a device's
bus numbers, MSI and MSI-X as optionals; a kind as a match for `host`; the scan from
another first bus; a topology over a span of 0, 1 and 2 nodes; what a reset of
`sim_config` goes back to, with and without `snapshot()`.

## pci_reset_test.cpp

`tests/pci_reset_test.cpp`: behind a root port, a switch, and behind that a disk with
MSI-X and a card of two functions with MSI, started by drivers. After `reset_below` all
4 KiB of each function are compared with what they were. A slot of the switch alone; too
little room (one place less than needed), no port; slow functions, silent ones, a late
link; another device in the place; a device that was silent before the reset, restored
from what was saved earlier; a bridge that was held in reset; bridges that name one bus or
a lower one; `port_above` through each bridge.

## Mutations

`mutations.json` holds the vendor ID checks of the read-only scan and of the reset, the
MSI mask register's offset, a bridge whose own BAR got no address, error reporting without
AER, the restore by levels, `host`, the kinds and `reset_below`, all killed. The runs from
when enumeration, the capability walks and the rest of the reset stepper were written were
not recorded.
