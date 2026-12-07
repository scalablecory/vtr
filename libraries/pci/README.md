# pci

Status: experimental (0.1.0).

PCI configuration space over a platform-supplied `config_access` (port I/O, ECAM or a
simulation): bridge-aware enumeration, BAR decoding and sizing, capability walking and
MSI-X setup (`vtr/pci/pci.hpp`). Header-only, portable, no allocation. Message addresses
and vectors for MSI-X come from the platform. Tested against a simulated configuration
space (`tests/pci_test.cpp`).
