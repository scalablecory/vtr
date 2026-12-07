# Library contract template

Each library README fills in these sections. Write "not applicable" rather than deleting a
section.

## Purpose and status
One paragraph; status is `experimental` until the independent release criteria are met.

## Targets and profiles
Hosted (Linux), freestanding, simulated. Which build profiles the library supports.

## Public API
The headers and their main types. Link to the standalone example.

## Ownership and lifetime
- Who owns each object and buffer, and when ownership transfers.
- What an awaiter, operation or handle may outlive, and what it may not.
- Which views are borrowed and what invalidates them.

## Cancellation
What cancelling each operation does, what it returns, and when resources are reclaimed.

## Locality and concurrency
Which core or context owns each object; what may be touched from an interrupt handler;
atomics used and why.

## Allocation
What allocates, from where, and how much; bounds and exhaustion behavior.

## Pay-for-use
Optional features, how they are selected, and what an unselected one costs (should be
nothing). Hot-type sizes asserted in tests.

## Verification
Tests, contract suites, fuzz targets, benchmarks.
