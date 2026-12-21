# Selected exchange-native sources: implementation and validation

Base e425f5679d27f298ab9c48ade0746d9d88bfde49. Status: partial, closing full
baselines and component gates remain to run. This is the selected exchange-native
unit, not production HTTP/root adoption, phase11b or M5 completion. Decision 0121
records the lead-approved concrete policy; the initial source/recycle/lifetime
inventory is m5-exchange-source-inventory.md. No frozen prototype was imported.

## Implemented boundary

The selected view forwards provider(), release_epoch() and released() without new
state. selected_buffer_ring gets its actual provider through that view, registers
an empty native ring before one bounded initial refill, and retains an owned source
observer. Valid exhaustion leaves empty/partial storage; invalid geometry throws.
Original source release/recovery queues refill. Native reader recycling still uses
the original ring engine and is not an original provider release. A real spare=1
TCP transfer proves recycling leaves the source epoch unchanged; unregister returns
the retained original lease and publishes once. Native streams retain their existing
kernel ownership through terminal CQEs, including borrowed foreign WRITE spans.

The actual NOP-saturation testcase occupies eight genuine native operation slots,
cancels a buffer-starved read and releases its source alias. One queued observation
publishes one buffer and retries a bounded waiter snapshot even when retry re-links.
After observing NOP CQEs and returning their slots, the test EXPLICITLY calls
source.notify_recovery(); that terminal retry publishes no additional buffer and
completes through its kick CQE. This is not automatic CQE/op-slot recovery wiring.
Automatic operation-slot/SQE availability publication is OPEN M5 composition/root
integration work, alongside actual HTTP/application source binding. No idle polling
or timer has been introduced to conceal that boundary.

selected_exchange_stream uses separate typed backend-owned ends. Link latency and
ordered borrowed WRITE delivery remain; source exhaustion schedules no retry timer.
The owned source observer only retries from queued publication. Close during active
observation preserves the executing observer frame through final suspend; that
finished owned frame remains until its backend/end is destroyed. Suspended observers
are destroyed/unposted at close. These distinct release points are proved with an
independent allocator free counter, not inferred from a successful transfer.

Asynchronous delivery allocation failure ends the first pending write io_failure,
aborts followers, preserves accepted peer bytes before reset and stops further retry.
Queued failure drains allocate no completion events. Deferred close/cancel schedules
terminal admission before unlink/terminal transition. A read retains its admission
pointer/reservation until the event ends it once; delivery is suppressed while it is
reserved, cancel/close overlap preserves canceled precedence. Terminal-event OOM in
noexcept close/cancel takes a named explicit panic; the child oracle distinguishes
it from terminate and exits without unwinding if incorrectly accepted. Initial write
event refusal leaves no issued node and a subsequent successful transfer works.
Selected backend registration owns new objects before owner-vector growth; the
ordinary make helper's registration-allocation weakness remains explicitly unchanged.

## Actual endpoint/source matrix

GCC14, Clang20 and ASan pass the actual selected provided-buffer TCP and simulated
exchange paths over both one-buffer fixed64 and refusing paged16384 sources. The
SAME shared suite proves successful unawaited data release/reuse, three local cancel
versus release races, no recurring acquisition, close with source/native ownership,
and two simultaneously exhausted endpoint pairs. Separate actual endpoint cases
prove explicit allocator recovery with zero live leases. Test-only bounded scheduler
delays observe native completion; acquisition itself never retries on a timer.

Native selected8 cases, simulated selected7, isolated allocation4 currently pass all
three profiles. Raw logs under /tmp/vtr-m5-exchange-source-cost include expanded
matrix, reservation, active-frame and final recycling checkpoints. Successful drop
diagnoses lost storage BEFORE fixture destructors; failed unpost diagnoses a queued
node BEFORE touching freed memory. Timeout/child bounds do not rely on an unrelated
abandonment guard. Full storage return is checked after native registration teardown;
kernel-ready retention is accounted separately before that boundary.

## Static and allocation costs

Strict default constructing witnesses are http_uring_bench (ordinary TCP exchange
through its adapter) and simulation_bench (ordinary simulated exchange). nm confirms
both actual paths. uring_bench alone is not an exchange witness. Exact base builds
use the assigned frozen /tmp/vtr-m5-exchange-source-baseline; no source edits were
made there. First and final footprint.py --symbols --same comparisons pass all four
GCC/Clang pairs: allocated text/rodata/data/bss deltas zero and zero symbol-name/size
differences. Root independently confirmed every allocated-section size map at the
first checkpoint. Default identities, fields and ordinary source bodies are preserved.
These are allocated-code/data observations, not complete debug-file byte identity.

| Selected witness | GCC64 | Clang64 | RISC-V32 |
|---|---:|---:|---:|
| Source view | 16 | 16 | 8 |
| Publication signal | 40 | 40 | 32 |
| Ordinary native buffer ring | 144 | 144 | n/a |
| Selected native binding | 160 | 160 | n/a |
| Ordinary/selected TCP handle | 8 / 16 | 8 / 16 | n/a |
| Ordinary/selected sim endpoint | 200 / 216 | 200 / 216 | n/a |
| Selected sim handle | 8 | 8 | n/a |
| Native observer frame | 160 | 128 | n/a |
| Sim observer frame | 168 | 128 | n/a |

Each native binding allocates one default-pool observer frame; each sim pair allocates
two. Constructor and suspended-close allocation/free intervals are asserted. Paged
refusal may separately allocate/free a slab record; the frame-free interval excludes
that independent cost. Active-close retention is described above. Frame sizes come
from actual selected test ELFs, before allocator trailer/bucket rounding; object/frame
sizes are not physical heap bytes or performance claims. frames.py omits GCC sim
observer names due its demangling limitation: frames-sim-gcc-raw.log preserves the
four exact DWARF frame names/offsets and DW_AT_byte_size0xa8. Other frame logs use the
existing frames.py tool. RISC-V32 is an object-only portable source-forwarding/layout
probe, not 32-bit hosted/native endpoint execution or a QEMU boot claim.

Raw initial artifacts are retained in cost/base-{gcc,clang} and current-{gcc,clang};
final-default-*.log and final-*-diff.log preserve final named build/diff output.
All jobs use six build/four tidy jobs, nice5 and normal check.py flags. No benchmark
batch, throughput/instruction speed claim, runtime allocator change or new capture
tool was introduced.

## Current mutations and retained history

Fourteen new focused entries are compiled, clean-baseline, killed and restored:
five in uring and nine in simulation. They cover release/recovery, bounded native
retry, queued observer destruction, actual data drop on both endpoints, zero-live
external recovery, registration/failure terminal behavior, read reservation and active
observer frame ownership. Existing async entry116 was additionally rerun CURRENT:
compiled1, clean1, killed1, actual exit0 (mutate-async-queued-current.log). All these
current kills use GCC; ASan separately validates the lifecycle and fault cases.

An attempted duplicate inline-publication mutant over the permanent native observer
compiled and had a clean baseline but timed out: inline resumption re-registers inside
the publication drain. Owning54703 ACTUALexit1, INVALID, NOT appended, NOT a kill;
source restored. Its original log is mutate-native-queued.log. The existing bounded
async116 primitive oracle supplies the current inline-publication proof instead.

Lead explicitly declined the broad old selection: uring23 entries/10oracles (~36min),
sim9/7 (~9min), plus the prior async whole-spec replay. Old selected indices are
uring14-19,39-43,45-56 and sim33-41. All old60uring+44sim entries are unchanged and
their original target strings remain unique. Ordinary ring bodies are byte-identical
before appended helpers; sim source is byte-identical after removing ONLY the added
mirror comment. Old uring exchange/progress/TAP and sim exchange oracle TUs, and
tap.cpp, are byte-identical. Six tool-classified image entries are actually native
uring_tap_netns Python/TAP wrappers, not QEMU.

Old uring historical evidence is57kills/3expected survivors from the prior bounds
report. Old sim entries alone do not prove execution; historical results are claimed
only where retained source-wait/bounds reports actually record them, with missing
execution metadata not promoted to proof. These are NOT current old kills and NOT
unchanged consumed whole-binary closure. Getter-only async changes leave old fields
and function bodies unchanged. Closing scope is fresh full ordinary baselines,
current focused/shared-helper proofs and full changed-component gates, per lead.

## Corrections and closing checks

Verification corrections, not ordinary production baseline failures: initial test used
a nonexistent main macro; initial shared oracle confused immediate completion with
inline coroutine resumption; initial native close oracle counted a legitimate
kernel-ready lease as lost; ASan caught a destructor-counter fixture declared after
its backend; initial observer-free interval also counted a paged refusal record.
Each was corrected, with original failed raw logs preserved. Independent lead review
also found selected deferred-terminal scheduling and read-admission holes; the
transactional terminal/reservation fixes and fault oracles above close those findings.

Pending normal closeout: complete ordinary baselines, final focused selection, full
uring/simulation/async-io gates, final artifact copy and metadata handoff. Outer and
last-line, production HTTP/root integration, automatic native-capacity notification,
independent mutable parts, reader growth/read_into and milestone declaration are NOT
RUN/NOT claimed here. Worker has not pushed or touched session stores/other sources.
