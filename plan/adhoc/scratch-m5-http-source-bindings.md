# HTTP source bindings work plan

Base c92f5e980b8e3f2bdfd92bf63e064b06fd5cd13a.

## Requested stopping checkpoint

PARTIAL WIP, NOT GATED; active goal PAUSED at user request. No phase ticks,
merge, push or cleanup. No jobs remain. This scratch stays as the resume record.

Implemented only the first selected request-acquisition branch and an initial real
simulated HTTP test scaffold. Existing four-parameter connection identity is intact;
selected source_stream carries source references and initial-idle deadline state.
Its constructor validates independently passed pools against bound providers.
server_config moved unchanged to its own header to respect server.hpp's size limit;
two mutation references moved with it, one obsolete ratchet entry pruned.

Approved policy superseding the proposal below: source wait and first-byte wait share
one absolute idle timeout from connection start, linked to server stop. Expiration
quietly closes. Initial deadline is consumed once; keep-alive uses normal deadlines.
No immediate peer EOF detection is promised while no request buffer is available.
Buffered/awaited responses must share one absolute write_timeout budget across source
acquisition, handler and output; cooperative handler stop includes it. Streaming logical
write allocation and sends share its absolute budget. Recovery after expiration must
not admit storage. Accepted native bytes retain terminal ownership/precedence.
Detach, error/fallback, admission503 and graceful-close scratch remain synchronous
provider tries derived from the capability. Response changes are NOT implemented.

Validation collected by the owning author:
- Baseline http_hello/http_uring_bench GCC actual exit 0, direct elapsed 3.15s;
  /tmp/vtr-m5-http-baseline-gcc.log and .time.
- Same baseline Clang actual exit 0, direct elapsed 3.32s;
  /tmp/vtr-m5-http-baseline-clang.log and .time.
- Original three HTTP headers source/size preflight passed.
- First edited GCC build actual exit 1, direct elapsed 8.75s;
  /tmp/vtr-m5-http-first-gcc.log and .time, full build/logs/linux-gcc-build.log.
  Test scaffold lacks the notifying pool header; unused fixture count() helper also
  fails -Werror. No successful selected build or test execution is claimed.
- Selected Clang, allocated-section/symbol comparisons, response paths, selected Linux
  listener/root, actual native HTTP controls, fixed/paged adverse lifecycle matrix,
  mutation kills, ASan, portable compile and gates: NOT RUN / not implemented.

Next step: repair test scaffolding, compile selected and ordinary witnesses with both
compilers, inspect every allocated section before expanding response APIs. Update
README/CHANGELOG/Files entries for new headers and test before release preflight.
Review initial deadline handling against first-byte and repeated-request controls.
Continue actual Linux/native/sim fixed plus refusing/recovering paged controls before
any completion claim. The remaining application/image roots stay open as next unit.

Inventory the HTTP acquisition sites and concrete callers; obtain lead selection of
the policy/signatures before changing APIs. Preserve default server instantiations
and measure constructing http_hello and http_uring_bench with both compilers before
expanding selected behavior. Implement and prove the selected path with actual
Linux, native and simulated HTTP parsing/response controls, fixed and paged sources.
Then focused mutations, lifetime/portable checks, complete gates and metadata handoff.

| Site | Current state/failure | Proposed selected behavior | Lifetime |
| --- | --- | --- | --- |
| connection::run initial input | try; 503 then finish | await request source, stop cancels | source, signal, queue outlive connection and leases |
| respond / respond_awaited initial output | try; 503 | acquire before synchronous respond; await response source | request input and parsed head retained across wait |
| response_stream copy/head/chunk/trailer | synchronous helper try; fail response | asynchronous allocation at existing coroutine sites; cancellation fails response | pending output/foreign body retained until terminal send |
| request::detach | synchronous try plus explicit budgets | synchronous source provider try; existing refusal and budgets | retained body lease may outlive connection; provider stays alive |
| send_raw / send_error | try; fallback input for error | bounded synchronous provider try, fallback unchanged | no dependency on recovery while shutting down |
| serve_with over-limit 503 | synchronous try; refuse | synchronous provider try; do not admit a waiter | source provider stays alive through rejection send |
| finish graceful close | reuse input; try either pool | reuse/try only, linger bound unchanged | no wait for scratch before close |

Proposed shape: append defaulted request/response storage policy parameters to
connection and propagate through serve_connection/serve_with/serve; ordinary policy
retains buffer_pool references and original branch structure. Selected policies derive
the synchronous provider solely from the capability's provider(), never from a second
independently supplied pool. Selected source API lives in its own public header.
No public request type rewrite: detach receives the derived buffer_pool provider.

Concrete callers: hello_exchange.cpp selects typed Linux exchange listener/ring and
HTTP request/response sources. exchange_listener.hpp must retain its ordinary class
for http_uring_bench. hello.cpp stays ordinary as a constructing witness. Native and
simulation controls must construct HTTP connections over actual selected adapters;
primitive-only source tests do not establish those bindings. examples/web-app/app.hpp
and host/image roots remain the next complete migration unit, keeping parent open.

Initial acquisition has no read-phase deadline before a request exists: server stop
cancels. Response waits need explicit existing write deadline/stop integration; bytes
already accepted by handlers or native writes must remain accounted until completion.
Peer-close while waiting and two connections with local cancellation need dedicated
HTTP controls. Refusing paged recovery must use explicit publication with no polling.
