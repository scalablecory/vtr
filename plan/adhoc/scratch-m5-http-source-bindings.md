# HTTP source bindings work plan

Base c92f5e980b8e3f2bdfd92bf63e064b06fd5cd13a; implementation not started.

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
