# acpi

Status: experimental (0.1.0).

Read-only ACPI table discovery (`vtr/acpi/acpi.hpp`): RSDP and XSDT/RSDT validation, table
lookup with checksums and bounds checks, and MADT processor/interrupt-controller summary.
No AML. Header-only, portable, no allocation; physical memory is reached through a
caller-supplied translation. Tested with synthetic and corrupted tables.
