# Native TCP close integration

2026-12-20. Partial: final integration checks and mutation closure remain pending.
Branch codex/m5-native-close-integration is rooted checked main cb79041d. Prototype
codex/m5-holes remains755e5681, with its artifacts untouched. No source-contract
adoption, performance verdict, phase/PLAN change or M5 closure is implied.

## Native-only boundary and refinement

Cherry-picks1c02791f/e02853dc/37d3035f/e5d48e1e/7bb945cd became
b370df1d/6fd3f79b/88832c34/c846b0f8/7bcd9f45. The one CHANGELOG conflict kept
native close entries and excluded the prototype held-buffer note. No prototype
adapter, parent commits or benchmark implementation was brought into main's graph.
Existing buffer, pool, async-io and held-buffer implementations are main's versions.

The initial main candidate exposed an inactive TCP cost: common wait_node.closed
widened the DHCP UDP receive initializer from movb to movw and added2bytes to that
coroutine and other UDP callers despite unchanged sizeof. The boot controls did not
exercise that boundary. The narrow refinement removes closed from common wait_node,
puts the read marker in existing read_wait_node and the write marker beside done_.
detach_conn uses its existing exact reader cast and write_op pointer (set before
native writer registration and valid while writer). Registration/cancellation and
slot layouts are unchanged. Delivered-read and completed-write precedence remain.

Refined source/size checks pass3files. Focused GCC build25steps14.2s, then native
61/TCP orphan5/native orphan2cases pass0.4/0.1/0.1s; real15.15s. Clang26steps
22.7s, the same68cases pass0.2/0.1/0.1s; real23.51s. Global spec validation
passes162specifications/5536entries. Existing close regressions and semantic faults
remain the correctness oracles; no assertion was weakened or new mechanism added.

## Current static evidence

All integration artifacts are retained in /tmp/vtr-m5-native-integration-scratch.
The MAIN KVM baseline remains pinned to6d29f0b3, SHA
de423a06f0b297ba518f14ccb59da664e0ad61e3eef3c25334f053d125f8c912.
6d29→cb790 changes only tools/docs, with no runtime/library/CMake/phase input.
Main A64/1core baselines were built by explicit named hello_web targets on clean
checked main:27steps43.5s and3steps39.3s. Their compiler/config/ELF provenance and
14102main input hashes are frozen; main source remained unchanged.

The refined KVM hello_web+layout build passes26steps49.6s (real49.72s). Its
retained tcp-only-marker-kvm inventory records text1074865→1075425 (+560), unchanged
rodata111840/data18232/bss581669, named bytes+572. The earlier named+568 is historical.
The actual LP64 pairs remain wait72/8,readnode80/8,read152/8,write152/8,
accept96/8,UDP136/8. Other architecture final costs/layouts require the refined build.

udp-refined.json plus raw disassemblies and normalized diffs prove the matched MAIN
DHCP receive/DNS ask/NTP loop coroutine instruction sequences are identical after
normalizing only branch/global addresses and RIP relocations. Opcodes, all other
operands and destination symbols are retained. Sizes are2390/4676/3639 in both;
instruction counts508/984/779 in both. DHCP again uses movb$0 at0x148 before UDP
await_ready. Thus the confirmed inactive initialization cost is removed; this is a
static code observation, not execution-speed or instruction-count measurement.

The first candidate's A64/1core inventories remain historical: text+2048/+544,
named+328/+569, other principal sections unchanged. a64-alignment.txt explains its
exact+2048 as nonzero symbol coverage+328 and uncovered gaps+1720; vector .balign2048
padding+1728 and other gaps−8. They must not substitute for refined final images.
Likewise initial32bit objects showed36/4,40/4,84/4,84/4,48/4,76/4; they are not
refined-layout or boot proof. KVM boot control has identical14source commands and
all14dependency records, no different inputs and identical whole ELF vs retained
6cdb control. A64's older prototype control fails input equivalence (lease.hpp) and
is not reused; a named MAIN A64 control build passed2steps1.0s, awaiting final capture.

## Check identities and remaining closure

The initial main candidate7bcd9f45 passed complete TCP/netstack gate809.45s,
build6/tidy4/nice5:14TCP and19netstack registrations on GCC/Clang/ASan, standalone
both and five freestanding link probes. full-native-gate.log retains that identity;
its netstack/shared results are historical after refinement. Pure TCP stages remain
valid: its17/10object test closures consume none of the three changed netstack files.
The initial page twin4cases and KVM/A64/1core QEMU pairs
also passed, with exact logs retained; refined affected validation remains required.

Actual selector sincecb790 has192entries across8specs: hello-web290,cxxabi95,
throw64,simulation22,DHCP632–35,netstack0–178,TCP0–3,freestanding0. Expected final
dispositions are190kills plus expected netstack74/77 survivors. Prototype-only HTTP,
uring and frames entries are not selected here. TCP0 is retained only with actual
17/17built-object dependency records, zero prototype-different inputs and unchanged
source/config identity. Other selected oracle closures consume main's changed
dependencies and are rerun; no unchanged-case-body equivalence is assumed.

Initial main new-six proofs passed: netstack176–1783compiled/3clean/3killed33.64s;
TCP1–3compiled/2clean/3killed7.71s. Netstack proofs require refined-source reproof;
pure TCP proofs remain valid through their unchanged source/config/input closure.
14106candidate inputs were verified restored, git clean, before that source change.
A new settled input manifest and final runtime kills follow refined static/functional
checks. Existing expected77 and corrected155 artifacts remain preserved by the
prototype report, without retrospective kill claims.

Remaining: refined A64/1core/static/layout and unselected evidence, complete affected
netstack gate/compositions, three netstack semantic proofs and bounded selected closure, then lead
review/merge, same-worker self-review and lessons. No outer/last-line or timing work.
