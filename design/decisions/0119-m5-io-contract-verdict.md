# 0119: M5 I/O contract verdict and remaining adoption

- Status: auto-accepted (decided by Codex under the active M5 goal delegation,
  2026-12-20; accepted requirements below include implementation still open)
- Date: 2026-12-20
- Phase: 11b
- Governs: `hal/linux/uring/`, `libraries/core/buffer/`, `libraries/core/pools/`,
  `libraries/io/async-io/`, `libraries/io/simulation/`, `libraries/net/http/`,
  `libraries/net/netstack/`, `libraries/platform/serial-port/`, `CLAUDE.md`,
  `ARCHITECTURE.md`, `design/architecture.md`

## Context

This supersedes [0053](0053-io-buffer-sources.md) and
[0054](0054-stream-contract-buffer-exchange.md), preserving their numbered proposals
and historical evidence. Main already has a local-token borrowed-write stream API
beside the general lease byte-stream API. The later tokenless whole-stream cancellation
experiment is a separate candidate. Its failed acceptance criteria cannot discard the
owner's WRITE requirements or make unbuilt source/receive mechanisms implemented.

## Alternatives

Importing the frozen prototype would accept measured request/syscall regressions,
local-read cancellation incompatibility and inactive costs. Dropping every new stream
API would discard binding borrowed WRITE behavior already implemented on main.
Keeping current APIs while accepting explicit remaining source and receive requirements
preserves working contracts without misrepresenting experimental mechanisms.

## Decision

- **1. Retained contracts.** Keep the current general byte_stream API and current
  local-token io::stream API. Existing local READ support remains optional current
  behavior; it is not acceptance of the proposed default replacement. Reject the
  measured tokenless/whole-stream replacement. No frozen runtime is imported.
- **2. Binding WRITE behavior.** The caller keeps immutable bytes alive until terminal
  completion; completion permits memory reuse. Arbitrary ordered outstanding writes
  take their place when write() is called. Borrowed spans can select slices of a larger
  retained buffer without splitting/counting it. Cancellation requests termination,
  never reclamation. General lease write/owned/gather forms remain available.
- **3. Source requirements, implementation open.** Accept the 0053 direction: optional
  source-bound reads wait for release/recovery without timed retry, spin or exhaustion
  refusal; composition roots bind sources; general operations accept foreign leases.
  Sources outlive streams, pending acquisitions and leases; release respects the
  source's owning core. Cancellation retains delivered storage until terminal ownership
  ends. Immediate completion is allowed without resuming another coroutine inline;
  release/cancel notifications schedule observation. Registration failures and foreign
  copies remain explicit backend/composition costs. No universal acquire signature or
  source policy is selected here. Linux, native and simulated implementations and real
  callers must pass shared lifecycle/exhaustion/recovery proofs before adoption is done.
- **4. Independent receive parts, implementation open.** Reject the tested universal
  ownership-table representation. Preserve the owner's independent mutable receive-part
  slicing goal from 0053 item 9 as open M5 work. Lease windows, borrowed WRITE spans and
  immutable local_slice do not satisfy it. A new design must support required sources
  and preserve strict zero inactive cost for plain leases. A selected root control
  retaining an original lease is only an unverified possibility, not a prescribed API.
- **5. Operation dropping.** Retain current terminal unawaited-operation dropping:
  dropping a successful completed read discards its data and releases its lease.
  Pending operations and completed-but-unresumed coroutine destruction retain their
  guards. Positive successful-data drop/release/reader-reuse verification remains open;
  existing canceled/starved completed-drop cases do not establish it.
- **6. Experimental mechanisms.** Do not adopt adjacent receive, parser changes, slop
  changes or the record endpoint from the frozen experiment. Whole-field output remains
  default. Unsupported migration, multiple-producer send ring, direct structured
  encoding and file transfer are answered experiment boundaries, not implemented
  features. Other unmet behavior, including reader arena growth and direct read_into,
  remains open. Linux kernel sockets remain first class; optional AF_XDP is outside M5.
- **7. Existing repairs.** Retain current-main PRV01/04 stable ownership/pending-read
  guards, PRV02 SEND/chunk/progress corrections and native TCP integration fixes.
  Conditional repairs and PRV03 table-lifetime documentation for rejected off-main
  source are inapplicable without import. Current HTTP detach prose is independently
  corrected: body storage is retained; the head lives in the request arena.

## Consequences

This verdict closes the experiment decision, not phase11b or M5. Source wait/binding,
independent parts and shared backend/caller adoption remain implementation work before
HTTP/3. No measured positive selected cost is newly accepted by this documents-only
unit. Existing repair costs retain their reviewed evidence. Strict unselected cost
remains zero; smaller net text cannot waive added fields, callbacks or recurring work.
No broad migration or compatibility shim follows from rejecting a replacement.

## Evidence

Canonical frozen reports are preserved on codex/m5-prototype-review (review source
80b574b3, independent review23ac977f, self-reviewe6e84d11), accessible with git show;
they are not source adoption. The fresh main review is
[the prototype review](../../plan/reviews/2026-12-20-m5-prototype.md).
For example: `git show e6e84d11:plan/adhoc/m5-http-comparison-results.md`.

- m5-http-comparison-results.md: frozen matched source5d9042a8 and main control1b7757d7;
  kernel tiny instructions8278.898 versus carry8930.645/append8903.652/adjacent9067.801,
  total calls2 versus2/2/2.008. TAP tiny13091.676 versus14438.418, calls2.005 versus2.009.
  Idle reductions do not meet the joint request/syscall criteria. Later-load wall
  observations are not quiet speed claims.
- m5-holes-results.md and m5-tap-closing-validation.md: full legacy bridge fails local
  pending-read cancellation; compatible cases do not prove full compatibility. Named
  holes are answered with supported/unimplemented boundaries.
- m5-parts-results.md: universal required-source support fails and strict inactive cost
  fails; ordinary ownership also adds instructions. This rejects a representation,
  not the independent-parts requirement.
- m5-parser-results.md: split regressions and protocol kernels above matched decoders;
  whole/split input and whole/piece output are separate comparisons.
- m5-value-constrained-results.md: bounded output/slop tests and object probes do not
  establish universal parser gains, ownership or zero inactive linked cost. Positive
  bounded safe-slop results remain valid historical evidence, without new adoption or
  permission to read outside an allocation.
- m5-adjacent-results.md and its integration/cost companions: selected functional
  evidence does not establish universal support or meet request/syscall criteria.
- m5-tls-record-results.md: functional record endpoint evidence is not a complete
  plaintext stream replacement; existing TLS byte-stream support stays.

Current-main repairs and their complete proof boundaries are recorded in
[adapter repair](../../plan/adhoc/m5-adapter-repair-results.md),
[SEND repair](../../plan/adhoc/m5-exchange-bounds-results.md), and
[native integration](../../plan/adhoc/m5-native-integration-results.md).
The [caller/source inventory](../../plan/adhoc/m5-contract-verdict-proposal.md) records
the resulting API and concrete missing notification mechanisms. No experiments rerun.
