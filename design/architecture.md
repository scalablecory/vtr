<!-- Imported 2026-12-06 from the December 2026 draft proposal (ARCHITECTURE-CPP23.md). -->
<!-- This is a draft. Decision records in design/decisions/ override it; where they disagree, -->
<!-- the record wins and this document is amended with a pointer to the record. -->

# C++23 Async Systems Platform

**Status:** Consolidated architectural proposal; C++23 language baseline, coroutine-native execution, zero-copy I/O and broad platform targets  
**Date:** December 2026  
**Scope:** Independent systems software project; no dependency on the FPGA project.

## 1. Vision

Build a from-scratch, high-performance C++23 systems ecosystem whose independently distributable libraries can be composed into a complete execution environment for asynchronous applications.

An application should be able to compile into a self-contained image that boots directly on physical hardware or inside a virtual machine. There is no separate guest operating system, conventional kernel/userspace boundary, process model, POSIX compatibility layer, or preemptive application-thread scheduler. The application and the system services it requires are linked together, and cooperative multitasking is expressed through C++20/23 language coroutines (`co_await`, `co_return`, `co_yield`) and the project's own asynchronous execution libraries.

Equally importantly, the libraries that make this possible must be useful outside that environment. The HTTP stack should be a competitive standalone HTTP client and server library on Linux using io_uring, not merely an HTTP implementation for a niche bare-metal platform. The same applies to the executor, allocator, network stack, TLS implementation, device drivers and other components.

**The bootable application platform is a composition of independently useful systems libraries, not the owner of those libraries.**

**A strict "don't pay for what you don't use" policy governs the entire ecosystem.** Unselected capabilities must not impose avoidable code size, state, initialization, allocations, synchronization, or steady-state processing costs. The cost of a selected capability must be attributable to the work it actually performs.

**Locality and ownership are architectural requirements.** The platform must be designed around the realities of modern memory hierarchies, cache coherence, NUMA, hardware queue placement, synchronization, allocation lifetimes and contention. It should favor exclusive ownership, asynchronous waiting and explicit resource lifetimes rather than treating memory allocation and communication as uniformly cheap operations.

The project should learn from the source code, issue trackers, design discussions, production incidents, feature requests and successes of existing projects. Its ambition is not merely to reproduce existing capabilities, but to develop modern, scalable, robust implementations informed by their experience and the needs of their users.

## 2. Goals and non-goals

### 2.1 Goals

- Build the project's systems components from scratch in C++23, using standard language facilities, compiler toolchains, and available standard-library facilities where appropriate.
- Make pay-for-use a mandatory architectural and release requirement at every layer, from standalone libraries to the complete bootable image.
- Treat every substantial component as an independently shippable product with a documented public API, tests, benchmarks, examples and release process.
- Support conventional hosted applications as well as OS-less applications.
- Support Linux KVM/QEMU, Windows Hyper-V, AWS and Azure VMs, x86-64 and AArch64 bare metal, Raspberry Pi Zero 2 W/3B/4B/5, RP2350 and ESP32-family microcontrollers; extend to other platforms through independent adapters.
- Design for high throughput, low tail latency, efficient memory consumption, multicore scalability and NUMA locality.
- Make cache locality, cache-line ownership, false-sharing prevention, NUMA placement and topology-aware scheduling explicit design requirements.
- Provide independently usable object pools, arenas, slab allocators and multiple general-purpose heaps with policy-selectable locality and lifetime behavior.
- Choose synchronization primitives based on ownership, contention, progress guarantees and measured costs; prefer asynchronous waiting to blocking an executor thread.
- Make asynchronous execution, cancellation, backpressure, bounded resource consumption and observability foundational.
- Adopt modern protocol standards, CPU capabilities, device offloads and asynchronous I/O mechanisms without imposing unnecessary overhead on older hardware.
- Make components independently testable, including deterministic simulation of protocol state machines and failure conditions.
- Provide an excellent developer experience for idiomatic coroutine-based C++23 applications.
- Boot rapidly into the application, with measurable startup stages and minimal unnecessary initialization.

### 2.2 Non-goals

- Reimplement a general-purpose operating system with traditional processes, system calls, userspace and kernelspace.
- Require POSIX compatibility, Linux ABI compatibility or complete hosted C++ standard-library compatibility for bare-metal applications.
- Make hosted applications adopt the entire platform to use one library.
- Support arbitrary hardware, every protocol extension or every hypervisor in the first release.
- Claim superior performance solely because the application has no separate operating system.
- Depend on existing third-party implementations of the core runtime, networking or protocol components as permanent implementation shortcuts.

The from-scratch commitment does not require recreating compiler toolchains, firmware, standards, test vectors, development tools or independent interoperability-test implementations. Cryptographic implementations require particular care: use established algorithms, not invented cryptography, and require independent review before production claims.

## 3. Architectural principles

| Principle | Implication |
|---|---|
| Application is the machine | A bootable application and its required services share a single execution environment. Privileged hardware setup remains necessary, but there is no conventional separate guest kernel. |
| Independent libraries | A component must not depend on the integrated platform merely because it belongs to the same project. |
| Async-native | No requirement to build async APIs on top of blocking operations. |
| Completion-oriented I/O | Explicit ownership of in-flight buffers, operations and completion events. |
| Multicore-first | Design for many cores early, while remaining efficient on small systems. |
| Locality-first | Favor core-local state, per-queue ownership, NUMA-aware allocation and explicit cross-core communication. |
| Ownership before synchronization | Prefer exclusive ownership and sharding; use fine-grained locks, atomic operations or message passing where their semantics and measured costs justify them. |
| Memory hierarchy awareness | Treat caches, coherence, TLBs, NUMA, DMA placement and data layout as part of architecture, not late optimization. |
| Lifetime-aware allocation | Select object pools, arenas, slabs or independent heaps based on lifetime, ownership and workload; avoid imposing an allocator strategy on unrelated consumers. |
| Strict pay-for-use | Unselected capabilities must impose no avoidable code, memory, startup or execution cost. Measure and verify this, not merely assume it from C++ abstractions. |
| Zero-cost composition | Use static composition and specialization where appropriate; runtime dispatch, shared state and other indirection must be justified by a selected capability or an unavoidable platform requirement. |
| Capability-based hardware | Expose optional hardware features without forcing every device to implement them. |
| Bounded resources | Enforce limits on tasks, queues, buffers, connections, streams and outstanding operations. |
| Deterministic core logic | Separate protocol state transitions from real clocks, devices, scheduling and allocation policies. |
| Observable by design | Integrate telemetry, tracing, stall detection, crash diagnostics and resource accounting from inception. |
| Evidence-driven engineering | Translate external research and measured performance into requirements and regression tests. |
| Safety and robustness | Explicitly document low-level safety invariants; handle malformed input, device failure and resource exhaustion. |

### 3.1 Strict pay-for-use architecture

This is a governing requirement, not merely an optimization preference. It applies equally to hosted libraries, bare-metal applications, drivers, protocols, the executor, and development-facing abstractions.

There are three distinct cases:

1. **Not included in the deployment:** an unselected feature must be structurally absent from the executable and from the layout of runtime objects, apart from unavoidable toolchain or platform metadata. It must not require initialization, reserved resources, background activity, or per-operation feature checks.
2. **Included but inactive:** a capability selected for runtime use may need discovery, negotiation or minimal control state. Defer expensive state, registration, worker tasks and buffers until needed; avoid recurring work on unrelated paths. Document any unavoidable inactive cost.
3. **Actively used:** its costs must correspond to the work requested. An abstraction must not introduce avoidable copying, allocations, atomics, locking or dispatch compared with an equivalent direct implementation. Benchmark rather than assume equivalence.

#### Composition and feature selection

- Prefer small, cohesive libraries, explicit CMake targets and build options and explicit composition roots. Optional adapters and subsystems must be optional dependencies, not mandatory imports hidden behind runtime flags.
- Use templates, concepts, constrained overloads, `if constexpr`, non-type template parameters, static dispatch and empty policies (`[[no_unique_address]]` where appropriate) where they provide measurable benefits. Make dynamic dispatch available for use cases that actually require runtime substitution, without forcing it on all consumers.
- Use compile-time target selection for known CPU architectures, device drivers and hypervisor interfaces. For a portable image with unknown hardware, discover capabilities once where possible and select an implementation outside the innermost hot loop.
- Use conditional compilation and separate types or sidecar state so disabled features do not inflate every connection, task, packet, stream or device object. A runtime `std::optional<T>` or an unused `std::variant` alternative is not necessarily free in memory layout.
- Do not rely solely on linker dead-code elimination: unused fields, initialization, feature checks and dependency unification can survive even when unused functions are stripped. Design target boundaries to prevent transitive link dependencies, global initializers, explicit instantiations or inconsistent preprocessor/ABI configurations from silently inflating a critical configuration.
- Provide minimal useful configurations and explicitly named convenience profiles; convenience must not be the only way to assemble the stack. No mandatory umbrella runtime or general-purpose compatibility layer.
- Balance specialization against duplicated machine code, instruction-cache pressure, compile times and maintenance. Where a shared implementation performs better overall, document the measurement and the cost model.

#### Concrete examples

| Deployment or configuration | Costs that must not be imposed unnecessarily |
|---|---|
| HTTP/1.1-only hosted client | HTTP/2 and HTTP/3 state machines, HPACK/QPACK tables, server routing, native NIC drivers or a bare-metal runtime |
| Plaintext-only service | TLS handshakes, certificate stores, crypto work or TLS-specific per-connection state |
| HTTP/3-only deployment | HTTP/1.1 parser and HTTP/2 framing state, unless explicitly selected for fallback or negotiation |
| HTTP library on Linux with io_uring | The project's TCP/IP implementation, paging code, interrupt handlers or hypervisor drivers |
| Direct hardware without storage | Filesystems, storage drivers, storage queues, caches or storage initialization |
| Single-core application | Cross-core queues, task migration, NUMA bookkeeping or synchronization required solely for multicore sharing; interrupt and device concurrency still need correct synchronization |
| Minimal Pi 3B appliance | x86-specific code, unused Pi 4/5 drivers, unrelated PCIe subsystems or server-only networking policies |
| Interrupt-driven idle mode | Busy polling or periodic wakeups that are not required by active protocol timers or platform duties |
| Telemetry compiled out | Instrumentation instructions, diagnostic field storage, event construction or formatting work for the omitted instrumentation |
| Optional protocol extension | Per-flow state and processing dedicated to the extension when omitted; mandatory protocol behavior remains intact |

#### Resource use across the stack

- Allocate resources on demand, within explicit budgets; avoid reserving worst-case memory for every connection or task. Allow deliberate preallocation and registration for deployments that select predictable latency or throughput.
- Support core-local/non-atomic ownership when ownership invariants allow it; cross-core and shared variants must be available separately. Do not use reference counting, mutexes or heap-allocated coroutine frames or type-erased task wrappers merely for API uniformity.
- Use borrowed views, buffer leases and scatter/gather I/O to avoid copies where safe and beneficial. Copying small payloads can be faster than managing a lease, so zero-copy is a capability and a measured policy, not a universal mandate.
- Separate fast paths from rare control, error and recovery paths. Do not remove necessary checks from untrusted input paths merely to improve a benchmark.
- Initialize only selected services and drivers. Avoid global registries, implicit worker pools, periodic maintenance and hidden service discovery unless selected or required for correctness.
- Keep diagnostics composable: select counters, tracing, sampling and management exporters independently. Production profiles should retain the essential safety, failure reporting and operational visibility required by their threat model.

#### Boundaries of the principle

Correctness, soundness, mandatory protocol semantics, resource bounds and security are not optional overhead. For example, DMA ownership, cancellation completion, memory ordering and input validation remain required wherever applicable. A compile-time single-core configuration must still account for interrupt/device concurrency. Runtime-negotiated protocols need the cost of supporting all offered alternatives; an application that offers only one protocol should not bear that cost.

The objective is not zero instructions or zero memory for every abstraction in isolation. It is no unjustified overhead relative to an equivalent implementation with the same semantics and guarantees, and no avoidable burden from capabilities the consumer did not choose. Any exceptions must be explicit, measured where feasible, and recorded as architectural decisions.

### 3.2 C++23 language and toolchain foundation

C++23 is the required source-language baseline. The coroutine machinery originated in C++20; C++23 does not supply a general-purpose standard `Task<T>`, executor or asynchronous I/O framework. Implement these as independent libraries. Do not assume C++26 sender/receiver facilities or a particular third-party executor. Provide optional interoperability adapters without making them core dependencies.

| Mechanism | Architectural use | Cost / constraint |
|---|---|---|
| Concepts and constrained templates | Narrow capability contracts, protocol/backend composition | Compile time and instantiation size; contracts still need semantic documentation and tests |
| `if constexpr`, non-type parameters, `[[no_unique_address]]` | Remove unused branches and policies; fixed capacities | Empty-policy layout and code elimination must be verified |
| `std::span`, `std::string_view` | Borrowed byte and string views | Do not extend lifetimes; never return a view into recycled storage |
| Move-only RAII handles | Buffers, DMA leases, operations, connection ownership | Explicit transfer and destruction; asynchronous teardown requires a separate awaitable |
| `std::expected` or equivalent | Typed, explicit operational failures | Check availability on freestanding toolchains; do not make exception support a prerequisite |
| `std::variant`, virtual interfaces, function pointers | Runtime-selected alternatives | Tag/layout or indirect dispatch cost; place selection outside tight loops |
| Allocator templates and optional PMR adapters | Caller-controlled memory domains | PMR virtual dispatch and resource lifetime are explicit choices |

Use compile-time composition for known capabilities, initialization-time dispatch for discovered hardware/CPU instruction sets, and runtime adaptation for changing load, topology, negotiated limits or device availability. Compile specialized implementations separately where instruction-set safety requires it; never execute unsupported instructions during probing. Prefer batch/connection-level dispatch over per-byte/per-packet dispatch. Measure code bloat and instruction-cache pressure against direct baselines.

Freestanding profiles shall not require exceptions, RTTI, a general-purpose heap, OS threads, dynamic loading, or hosted standard-library initialization. Hosted profiles may opt into these facilities. Define compiler/runtime support, startup and linker scripts, `.data`/`.bss`, static initialization, TLS (thread-local storage), atomics, compiler helper routines, guard variables, unwind policy, termination and ABI boundaries per target. C++23 freestanding availability varies by compiler and library version; maintain a feature-probe matrix rather than assume full support. Avoid requiring C++ modules in early builds until cross-toolchain packaging is proven. Build with GCC and Clang where supported, and MSVC for hosted Windows where practical; vendor-targeted toolchains must pass coroutine and atomic correctness tests. Keep exceptions from crossing incompatible boundaries. Prefer explicit ownership and lifetime contracts, hardened bounds checks, sanitizer-enabled hosted builds and fuzzing; C++ does not enforce memory safety or core affinity in the type system.

## 4. Overall architecture

```mermaid
flowchart TD
    A[Hosted C++23 applications] --> L[Independent systems libraries]
    B[Bootable C++23 applications] --> L
    L --> H[Hosted adapters]
    L --> N[Native platform and device adapters]
    L --> S[Deterministic simulation]
    H --> U[Linux io_uring / epoll]
    H --> W[Windows IOCP]
    H --> R[Other runtime adapters]
    N --> K[KVM / QEMU / VirtIO]
    N --> V[Hyper-V / VMBus]
    N --> X[x86-64 physical hardware]
    N --> P[Raspberry Pi / MCU / cloud targets]
```

Applications may use any subset of the libraries. Hosted adapters integrate with an existing OS; native adapters provide direct device and CPU access; simulated adapters provide controlled time and reproducible I/O events.

### 4.1 Dependency rules

- Portable protocol implementations must not import platform-specific hardware or hypervisor APIs.
- HTTP must not require the project's own TCP, TLS, QUIC or executor implementations.
- TCP and QUIC must not require the integrated application runtime to run or be tested.
- Low-level device drivers should depend on explicit CPU, DMA, bus and interrupt interfaces, not the application framework.
- Keep low-level primitives freestanding-compatible and avoid mandatory allocation. Portable libraries may use supported C++23 standard-library facilities; hosted adapters may use hosted facilities. Verify each target toolchain, library subset and runtime dependency.
- Keep shared abstractions narrow and stable; avoid a mandatory umbrella library containing unrelated facilities.
- Adapters bridge incompatible external APIs without introducing dependencies on those APIs into protocol cores.
- Avoid cyclic dependencies. Separate interfaces, implementations and composition roots when necessary.
- Each library should be buildable, testable and benchmarkable outside the full application image.
- No dependency may introduce unrelated implementation code, state or initialization into a minimal consumer. Test configuration consistency and transitive link dependency graphs in representative downstream applications.

## 5. Independently shippable library ecosystem

The names below describe candidate responsibilities, not final library or repository names. Some may be grouped or split based on API cohesion and research findings.

| Component | Standalone deliverable |
|---|---|
| `buffer` | Owned and leased buffers, segmented memory, pooling, scatter/gather and registered/DMA memory adapters. |
| `async-io` | Completion-oriented I/O contracts, operation lifecycle, cancellation and capability discovery. |
| `uring` | Native C++ Linux io_uring implementation and safe high-level operation APIs. |
| `iocp` | Windows completion-port I/O implementation. |
| `executor` | Cooperative async execution, core-local scheduling and structured task lifecycle. |
| `sync` | Async locks, semaphores, channels, notifications, fine-grained synchronous primitives and verified lock-free structures where appropriate. |
| `allocators` | Independently selectable general-purpose heaps, slab/size-class allocation, arenas, remote frees and locality-aware placement. |
| `pools` | Typed object pools, bounded leases, recycling, bulk operations and optional per-core/per-node caches. |
| `topology` | CPU/cache/NUMA/device topology discovery and placement policies with hosted and native providers. |
| `collections` | High-performance data structures, including specialized queues, maps and rings. |
| `time` | Monotonic clocks, timers, deadlines and scalable timer structures. |
| `crypto` | Established cryptographic primitives, constant-time implementations and CPU acceleration. |
| `x509` | Certificate parsing, path validation and related encoding primitives. |
| `tls` | TLS state machines, handshakes, records, resumption and cryptographic-provider interfaces. |
| `ethernet` | Ethernet framing, VLANs and packet primitives. |
| `ip` | IPv4/IPv6, ICMP, neighbor discovery, routing and packet processing. |
| `tcp` | Independent TCP transport, connection lifecycle, congestion control and loss recovery. |
| `udp` | UDP datagrams and transport endpoints. |
| `quic` | QUIC transport, streams, recovery, congestion control and migration. |
| `dns` | DNS codecs, asynchronous clients, caching resolver and optional server capabilities. |
| `http` | HTTP/1.1, HTTP/2 and HTTP/3 client and server libraries. |
| `storage` | Async block I/O, request queues, persistence semantics and optional higher-level storage interfaces. |
| `nvme` | NVMe controller, queue and namespace support. |
| `pci` | PCI/PCIe discovery, configuration, BARs and capabilities. |
| `usb` | USB host/controller and device-class infrastructure. |
| `virtio` | VirtIO transports, feature negotiation and device implementations. |
| `vmbus` | Hyper-V guest communication and synthetic device support. |
| `device-tree` | Flattened device-tree parsing and hardware discovery. |
| `acpi` | ACPI table parsing and platform discovery. |
| `arch-x86` | x86-64 CPU, MMU, interrupt and low-level hardware primitives. |
| `arch-arm` | AArch64 CPU, MMU, interrupt and low-level hardware primitives. |
| `drivers-*` | Independently testable device implementations for physical hardware. |
| `platform` | Bootstrapping, hardware composition and integrated bare-metal application execution. |
| `telemetry` | Metrics, tracing, diagnostics and event collection. |
| `simulation` | Deterministic schedulers, virtual devices, fault injection and replay. |
| `web` | High-level application framework: routing, middleware and service lifecycle. |
| Build tooling | CMake-oriented commands and boot-image generation, packaging and deployment support. |

A CMake-based monorepo with independently consumable targets is a sensible initial development model. Export package configurations and support static linking; hosted shared libraries are optional and require explicit ABI policies. Independent publication and semantic versioning are required outcomes; separate repositories are not necessarily required.

## 6. Asynchronous I/O and buffer ownership

The common I/O foundation is a major architectural decision because it must serve hosted and native implementations efficiently.

Conventional readiness-oriented read/write APIs are useful for compatibility, but should not be the only native interface. Completion-oriented I/O needs to represent memory ownership across an operation that may continue after its initiating coroutine or operation handle is abandoned.

| Environment | Native I/O mechanism |
|---|---|
| Linux | io_uring submission and completion rings |
| Windows | Overlapped I/O and IOCP |
| Ethernet NIC | DMA descriptors and device completions |
| NVMe | Submission and completion queues |
| VirtIO | Virtqueues and completion notifications |
| Hyper-V | VMBus channels and synthetic device messages |
| Simulation | Controlled, reproducible completion events |

An illustrative API, not a finalized contract (project-defined `Task`, `Result`, and `ReceiveCompletion`):

```cpp
template<class Buffer>
struct ReceiveCompletion {
    Buffer buffer;
    std::size_t transferred;
    IoStatus status; // success, EOF, cancellation or failure
};

template<class Transport, class Buffer>
concept AsyncReceive = requires(Transport& transport, Buffer buffer) {
    transport.receive(std::move(buffer));
};

// Move ownership to the operation before submission. The operation,
// not the caller's coroutine frame, owns in-flight memory.
Task<void> consume(auto& transport, auto& pool) {
    auto lease = co_await pool.acquire();
    auto completion = co_await transport.receive(std::move(lease));
    // Check status and use only the initialized, completed range.
    co_return;
}
```

The concept above is intentionally only a structural sketch; production concepts must constrain the completion type, ownership and awaitability semantics. A completion returns a lease even on ordinary errors where safe; an abandoned operation retains its lease independently until terminal backend release.

A buffer must remain valid and inaccessible for conflicting use while a device or kernel owns it. The operation implementation must retain or otherwise safely manage this ownership even if the caller abandons its operation. Generic borrowed buffers should only be supported where their lifetimes and operation termination can be enforced safely.

### 6.1 Required semantics

- Explicit submission, completion, errors, partial progress and cancellation.
- Distinguish abandoning a coroutine or operation handle, requesting cancellation, observing terminal completion and reclaiming resources.
- Ensure late completions cannot access reclaimed memory or mutate reused operation slots.
- Support owned buffers, pool leases, segmented buffers and scatter/gather I/O.
- Support batching, multishot operations, provided-buffer pools and registered memory when available.
- Support concurrent send and receive where the underlying transport allows it.
- Separate generic buffer ownership from backend-specific pinning, registration, DMA mapping and coherency requirements.
- Model resource exhaustion, queue capacity, deadlines and backpressure explicitly.
- Provide efficient adapters for existing readiness-oriented C++ APIs; do not assume compatibility can always be zero-copy.
- Define stream, datagram, packet and block interfaces separately rather than forcing them into one abstraction.

### 6.2 Hardware capability model

Expose features such as RSS, checksum offload, segmentation, multiqueue, hardware timestamps, zero-copy receive and memory registration as discoverable capabilities. A backend should exploit advanced hardware without compromising portability or correctness on minimal devices.

### 6.3 Zero-copy-by-design buffer library

Buffers are foundational, independently shippable primitives used by every I/O-oriented subsystem. Pass backing allocations across layers; do not impose a new byte buffer at each protocol boundary. A typical native receive path is NIC DMA lease → Ethernet/IP views → TCP ordered segment chain → HTTP parser → application-visible header and body slices. The transmit path accepts owned/borrowed segments and generates scatter/gather descriptors without coalescing unless required. A proxy should be able to transfer a received body lease into an outbound operation.

| Primitive (illustrative names) | Purpose |
|---|---|
| `Buffer`, `MutableBuffer`, `BufferLease` | Exclusive RAII ownership, writable extent, pooled reuse |
| `BufferView`, `std::span<const std::byte>` | Temporary borrowed views; no reference-count operations |
| `BufferSlice<Owner>` | Retained immutable slice with explicit backing ownership |
| `LocalSharedBuffer`, `SharedBuffer` | Core-affine non-atomic and cross-core atomic reference counting respectively |
| `BufferChain`, `BufferCursor` | Logical segmentation, delimiter search, cross-boundary slicing, contiguous SIMD fast paths |
| `IoVector` | Scatter/gather submission with bounded descriptor counts |
| `StaticBuffer`, `DmaBuffer`, `RegisteredBuffer` | Fixed storage or device-specific mapping/registration contracts |

```cpp
template<class Owner>
class BufferSlice {
    [[no_unique_address]] Owner owner_;
    std::size_t offset_{};
    std::size_t size_{};
    // Checked construction; immutable backing and validated range.
public:
    std::span<const std::byte> view() const noexcept;
};
```

Borrow by default for synchronous inspection; move exclusive leases when ownership transfers; use local reference counts for same-core shared immutable storage and atomic counts only for genuine concurrent sharing. No mandatory `std::shared_ptr`, per-slice control-block allocation or atomic operation. A local slice must not escape to another core without an explicit safe promotion, copy or transfer. A non-owning view must not outlive its backing lease, cross a suspension where lifetime is not guaranteed, or survive pool reuse. Mutable access requires exclusive ownership and no active DMA readers/writers. Define initialized-byte ranges, alignment, cache maintenance and memory ordering independently of reference counting.

TCP reassembly should retain ordered slices rather than copy into a contiguous receive buffer. Parsers must handle arbitrary segmentation, including headers spanning buffers, and use vectorized contiguous fast paths with boundary-safe tails. HTTP/1.1 names, values and body chunks may directly reference plaintext TCP storage; HPACK/QPACK output can reference decoded or stable table storage only while its lifetime is protected. TLS/QUIC authentication, compression and encoding may require transformation; use in-place processing where safe and compatible, otherwise write directly into suitable output buffers. Never expose unauthenticated plaintext. No promise of end-to-end zero-copy on all OS/device backends.

Copy deliberately when it is cheaper or safer: small long-lived header values, remote NUMA memory, incompatible DMA alignment, fragmented spans, transformations, excessive descriptor counts or pool pressure. Retaining a 32-byte header in each of 10,000 separate 64 KiB buffers pins 625 MiB instead of 312.5 KiB of payload storage if compactly copied (excluding overhead). Support explicit `retain`, `detach`/copy, transfer and coalesce operations; charge backing capacity as well as logical bytes to retention budgets. Backpressure and admission control must prevent unbounded pinned or retained memory. Do not reuse an RX/TX/registered buffer until all device/backend, retransmission and consumer obligations have ended.

### 6.4 Completion and coroutine lifetime contract

A logical operation result, cancellation request, coroutine destruction, kernel completion, DMA ownership release, TCP ACK/retransmission release and final slice release are distinct events. Cancellation is not a memory-reclamation guarantee. Operation records must survive independently of abandoned callers, with generation identifiers or equivalent protection against stale completions; no resumption of a destroyed coroutine handle. Register completion and continuation using a race-safe state machine that handles completion before, during and after suspension. Publish continuation state before permitting concurrent resumption; an `await_suspend` implementation must not access an awaiter that can already have been destroyed by a resumed coroutine. Test inline completion, cancellation races, multishot termination, late completions, send-zero-copy notifications, device reset and shutdown. Backend-specific terminal events and DMA barriers are part of the ownership contract.

## 7. Cooperative execution and multicore scalability

Favor one executor per logical execution core, with explicit ownership of I/O queues and connection state where practical. Consider configurable affinity, NUMA locality, SMT topology and core isolation rather than assuming every logical core has identical resources.

```mermaid
flowchart LR
    NIC[Multiqueue NIC / RSS] --> Q0[RX/TX queue 0]
    NIC --> Q1[RX/TX queue 1]
    NIC --> QN[RX/TX queue N]
    Q0 --> C0[Core 0: executor, connections, local pools]
    Q1 --> C1[Core 1: executor, connections, local pools]
    QN --> CN[Core N: executor, connections, local pools]
    C0 <--> M[Bounded cross-core messaging]
    C1 <--> M
    CN <--> M
```

The design should enable core-local allocation and timers, avoid global locks on steady-state packet paths, and batch cross-core communications. Shared resources, listeners, connection migration, routing updates and imbalanced traffic need explicit coordination policies. Some devices expose fewer queues than cores; the runtime must also support queue-sharing and software steering.

### 7.1 Scheduling and fairness

A `co_await` does not guarantee suspension: `await_ready()` may return true or the awaiter may transfer control immediately. Unbounded computation or an always-ready sequence of operations can monopolize a cooperative executor.

Required capabilities include:

- Cooperative execution budgets and bounded polling of I/O sources.
- Targeted wakeups, wake coalescing and race-free idle transitions.
- Static and dynamically allocated tasks where appropriate.
- Structured task lifetime, cancellation and graceful shutdown.
- Scheduling groups and weighted service where workloads require them.
- Stall detection, task diagnostics and stack capture where feasible.
- Optional dedicated cores or explicit offload for expensive computation.
- Interrupt-driven idle, busy polling and adaptive hybrid modes.
- Explicit policies for cross-core task movement and explicitly core-affine coroutine frames and tasks.

Cooperative budgeting can constrain runtime-owned operations, but cannot guarantee timely yielding by arbitrary application code. Hardware interrupts may still be used for device service, watchdogs and diagnostics; that does not imply a preemptive application scheduler.

#### Coroutine runtime implementation

Use compiler-generated stackless coroutines as the primary application programming model. Implement a move-only, policy-selectable `Task<T>`/operation awaitable using `std::coroutine_handle`, `promise_type`, `initial_suspend`, `final_suspend`, and explicit continuation ownership. Specify lazy versus eager start, single-consumer versus shared results, cancellation, error propagation, executor affinity and who destroys the frame. Prefer lazy tasks and explicit structured scopes as an initial design, not a universal requirement. Structured scopes cancel and join children before releasing referenced state; detached tasks require an explicit owner, failure sink and resource budget.

- Use symmetric transfer where appropriate to avoid recursive resume chains, while respecting fairness budgets. Batch wakeups and queue only when required. `co_await` is a suspension opportunity, not a mandatory scheduler round trip.
- A coroutine frame can allocate even when its return type is small. Support promise-level allocation hooks, caller-provided arenas/pools and fixed-capacity frame allocators. Compiler allocation elision is an optimization, not a correctness or no-heap guarantee. Test frame size, alignment, allocation/failure paths and destruction. For strict no-heap builds, use bounded frame storage or explicit state machines where compiler/toolchain support cannot guarantee the budget.
- Do not hold ordinary mutexes, interrupt-disable guards, borrowed stack references with insufficient lifetime, or ephemeral DMA views across suspension. Avoid capturing coroutine lambdas whose closure can die before the frame; pass owned values as parameters or use named coroutine functions. Destroy suspended frames only when no continuation or callback can resume them.
- Provide cancellation tokens/scopes and explicit async `close`/`join`; RAII destructors remain synchronous and must not block the reactor waiting for work that needs it to progress. Distinguish task cancellation from operation cancellation. Explicitly define `unhandled_exception` and failure handling for exception-enabled and exception-disabled builds.
- Use dedicated core-local queues and frame pools by default for selected multicore profiles. Cross-core scheduling and shared tasks are opt-in. External interrupts should publish completions through a documented interrupt-safe handoff rather than run arbitrary application continuations in an interrupt handler.
- Support minimal `when_all`/`when_any`, bounded task groups, timers, async channels and explicit `yield()` through independently selectable facilities. Do not introduce hidden threads or mandatory type erasure. Validate stack depth, coroutine-frame allocations, resume/suspend cost, cancellation and teardown under stress.

### 7.2 Memory hierarchy and data layout

Locality of reference is a first-order design input for every component, including hosted libraries. Specify both temporal locality (reuse of recently accessed data) and spatial locality (useful adjacent data), and consider instruction-cache locality as well as data caches. Document which execution contexts read and mutate each hot field, how often, and where that memory resides.

- Keep frequently accessed state compact. Separate hot and cold fields when doing so reduces cache footprint without introducing excessive pointer chasing. Consider structure-of-arrays for batch processing and array-of-structures for object-oriented access; measure both against real access patterns.
- Prefer contiguous, densely packed structures, compact indices and bounded working sets where appropriate. Avoid chains of allocations and virtual dispatch on hot paths unless their benefits justify the additional indirection.
- Distinguish read-only sharing, intentional writable sharing, and accidental writable sharing. Keep independently written per-core counters, producer/consumer indices and other contended fields on separate cache lines where measurements support it. Group fields that are normally accessed and modified together.
- Treat destructive interference size and cache topology as platform properties. C++ `alignas(...)` can express a selected alignment, but hard-coding 64 bytes as a universal cache-line size is not a portable strategy. Account for allocation alignment and array stride; padding everything may waste memory and increase cache/TLB misses.
- Use per-core statistics and periodic aggregation rather than updating one global atomic on every request or packet. Publish read-mostly configuration via immutable snapshots where appropriate; do not make every access pay for reference counting if the lifetime can be established otherwise.
- Investigate software prefetch, branch layout, SIMD, batch processing, huge pages and cache-aware lookup algorithms against representative workloads. None should be mandatory where it provides no benefit. Consider TLB pressure, cache associativity, page walks, memory bandwidth, instruction-cache footprint and pointer-chasing latency, not just instruction counts.
- Evaluate memory layouts on x86-64 and AArch64. Cache coherence between CPUs does not imply coherent DMA; use platform-specific DMA synchronization and device barriers where required.

### 7.3 Topology, NUMA and ownership

The placement model must understand logical CPUs, physical cores, SMT siblings, shared cache domains, NUMA nodes and device locality. Expose this through an independent topology library with pluggable hosted, native and simulated providers. Do not assume that CPU IDs, sockets or NUMA nodes are contiguous, that all memory has identical latency, or that a virtual machine exposes the host's full topology.

A proposed default for a large network server is one pinned reactor per selected logical core, with its connection state, timer structures, queues, allocator caches and frequently accessed buffers local to that reactor. Place device queues and DMA memory on the associated NUMA node when the OS, firmware and device permit. Use RSS and flow steering to maintain ownership; software steering is the fallback when queue counts or hardware capabilities do not match the executor topology.

```mermaid
flowchart TB
    NIC[Network device] --> QA[Queue group A]
    NIC --> QB[Queue group B]
    subgraph NA[NUMA node A]
        QA --> A0[Reactor 0 / local cache]
        QA --> A1[Reactor 1 / local cache]
        A0 --> HA[Node A heaps and pools]
        A1 --> HA
    end
    subgraph NB[NUMA node B]
        QB --> B0[Reactor 2 / local cache]
        QB --> B1[Reactor 3 / local cache]
        B0 --> HB[Node B heaps and pools]
        B1 --> HB
    end
    A0 <-->|Explicit bounded messages| B0
```

The diagram is illustrative: actual NIC placement and queue-to-node associations depend on topology and may not permit local device access from both nodes.

- Prefer local work and local allocation first, then same-node redistribution, then cross-node work if the benefit outweighs transfer costs. Consider application-level load balancing, skewed flows and long-lived connections rather than assuming RSS alone balances load.
- Connection ownership migration, when supported, must transfer protocol state, timers and outstanding operations safely. Moving a task does not automatically move its memory or device queue. Distinguish movable computation from stateful I/O ownership.
- Support first-touch placement and explicit node allocation where appropriate on hosted systems, with native equivalents on bare metal. Define fallbacks for node exhaustion, restricted affinity, missing topology and oversubscribed VMs; report when locality cannot be guaranteed.
- Make cross-core transfers bounded and preferably batched; use explicit ownership transfer, local processing and remote-return queues instead of arbitrary shared mutations. Account for cache-coherence traffic even within a NUMA node.
- Do not require work stealing or NUMA bookkeeping for single-core deployments. Provide a compact UMA/single-node profile for small machines, including Raspberry Pi boards. Topology discovery must be optional for standalone libraries that do not need it.

### 7.4 Synchronization and progress policy

The objective is to minimize coordination while preserving safety, fairness and forward progress, not to maximize the number of lock-free algorithms. A lock-free algorithm can be slower than an uncontended lock because of repeated compare-and-swap failures, cache-line bouncing and reclamation overhead. Fine-grained locks can likewise be counterproductive when excessive lock metadata or multiple acquisitions increase overhead.

| Access pattern | Preferred starting point |
|---|---|
| Exclusively owned or core-local state | No lock or atomic operation; express ownership with move-only RAII handles and explicit affinity contracts. |
| One producer and one consumer | Bounded SPSC ring with separate producer/consumer ownership; use atomics only for publication and reclamation. |
| Many producers, single owner | Bounded MPSC queue, sharded ingress or batched messages; assess producer contention. |
| Read-mostly shared state | Immutable snapshots, versioned publication or RCU-style techniques with explicit reclamation. |
| Short, bounded shared mutation | Fine-grained or sharded lock when contention and hold time are acceptably low; avoid spinning on a core needed by the owner. |
| Contended wait or uncertain wait duration | Async mutex, semaphore, channel or other suspension-based synchronization with targeted wakeups. |
| Proven high-contention or nonblocking requirement | Evaluate a lock-free or wait-free design with explicit progress, memory ordering and reclamation guarantees. |

Synchronous critical sections must be bounded, nonblocking and must not span an `co_await`. Async guards may span an `co_await` only if their semantics explicitly require it and their lock ordering, cancellation and liveness are understood. On a cooperative reactor, spinning or blocking on work that can only be completed by another task on that same reactor can deadlock the system. Async waiting must be the normal response to I/O, resource exhaustion and prolonged contention, not a blocking OS call concealed behind an async function. Hosted compatibility adapters may offload unavoidable blocking work to bounded, optional workers; native drivers may use short bounded polling when required by hardware or a selected polling policy.

For each shared structure, document linearization points, memory-ordering requirements (including on weakly ordered AArch64), lock ordering if relevant, wakeup races, cancellation behavior, starvation/fairness guarantees, and object lifetime. Distinguish lock-free system-wide progress from wait-free per-operation progress. Handle ABA, generation reuse and deferred reclamation explicitly; consider epochs, hazard pointers, reference counting or ownership transfer as appropriate, with memory retention and stalled participants accounted for. Use concurrency model checking and stress tests; an absence of deadlocks during benchmarking is not a proof of correctness.

### 7.5 Allocation architecture and lifetime domains

Memory allocation is an explicit architectural layer. A process-wide global heap must not be the compulsory source of every object in every library. Provide a composable allocator family with a portable backing-memory interface and optional native or hosted providers. Callers should be able to supply allocation policies and resource budgets, and select only the primitives they need. Use allocator-aware templates, typed resource handles and optional `std::pmr::memory_resource` adapters. Do not mandate virtual dispatch through PMR or a process-wide default resource on local hot paths. Allocation failures and alignment contracts must be explicit.

| Allocation strategy | Intended use | Key constraint |
|---|---|---|
| Inline or stack storage | Small fixed-size state and short-lived scratch | Avoid oversized future state and stack exhaustion. |
| Typed object pool / slab | Connections, tasks, request metadata, timer nodes, I/O operation records | Recycle only after all references and in-flight operations are finished. |
| Buffer pool / size classes | Packets, TLS records, HTTP body segments and DMA buffers | Account for registration, alignment, ownership and fragmentation. |
| Arena / bump allocation | Request-scoped parsing, temporary protocol metadata and grouped lifetimes | Reset only when all dependents are finished; run destructors where required. |
| Independent general-purpose heaps | Application data, long-lived state, per-core or per-node domains, subsystem isolation | Explicit ownership, deallocation routing and budget accounting. |
| Page or extent allocator | Heap backing, large buffers, page tables and large regions | Support alignment, mapping, NUMA placement and reclamation. |
| Dedicated DMA/registered memory | Device descriptor rings and kernel/device I/O buffers | Separate physical/virtual mapping, pinning, coherency and completion lifetime. |

A proposed composition is a backing page provider feeding independent heap domains, with local size-class caches, slabs, typed pools and arenas layered on top. Pools and arenas may also be backed directly by suitable memory providers; no mandatory universal heap layer is necessary. Separate general-purpose heaps should be real independently managed allocation domains when selected, not merely labels on a global heap. Hosted backends may reserve/map memory through the operating system; native providers manage physical pages and virtual mappings. Small deployments can collapse domains where isolation or NUMA locality is not required.

```mermaid
flowchart TB
    P[Backing page / memory provider] --> H0[Core or NUMA-local heap]
    P --> H1[Independent application / subsystem heap]
    P --> D[DMA / registered memory domain]
    H0 --> O[Typed pools / slabs]
    H0 --> A[Request or connection arenas]
    H1 --> G[General-purpose application allocations]
    D --> B[Device buffer and descriptor pools]
```

Required allocation policies and safety properties:

- Allocate on the owning core/node where practical; prefer local allocation and deallocation paths with no unnecessary atomics. Route cross-core frees to the originating allocator via batched remote-return queues or a measured alternative. Handle allocator teardown, core removal where supported, and orphaned allocations explicitly; never depend on an owner that has already stopped servicing frees.
- Use bounded, optionally adaptive caches and pools with high/low watermarks, refill and trimming strategies. Avoid multiplying large reserves by the number of cores. Support preallocation for predictable workloads and lazy allocation for sparse workloads. Provide budgets and fair pressure handling across domains, including reclaim of unused cached objects.
- Separate logical object lifetime from underlying storage lifetime. An abandoned coroutine, returned request, arena reset or cancelled operation does not prove a device/kernel has stopped using its buffers. Reclaim after terminal completion, including late completions and device reset handling. A pool lease should make misuse difficult through move-only RAII leases and checked ownership transitions.
- Define initialization and reset semantics for pooled objects. Drop contained resources correctly, prevent stale metadata or cross-request information disclosure, and clear sensitive material when required; avoid indiscriminate clearing of unused storage when safe alternatives exist. Avoid retaining disproportionately large buffers or references through pooling.
- Prefer arena lifetime grouping when it avoids individual frees, but do not pin an entire request arena behind an unrelated long-lived stream or asynchronous operation. Make escaping allocations explicit (copy, promote, transfer ownership or use a distinct domain).
- Define alignment, allocation failure, overflow, fragmentation, resizing, large allocation and reclamation semantics. Use checked arithmetic, explicitly supported fallible APIs and admission control in bounded networking paths. An infallible API or global allocator may have different OOM behavior; do not imply that all allocation can be recovered transparently.
- Support bulk allocate/free, object reuse and optional local caches when they improve amortized cost. Track live, cached, reserved, committed, mapped and pinned bytes separately; pooling that hides retained memory is not an optimization for memory-constrained consumers.
- Keep global allocator compatibility optional. Independently usable libraries should be able to use caller-provided buffers, a selected heap, an arena or their own bounded pool without importing the platform or replacing the entire host process allocator.

### 7.6 Example: locality-aware HTTP request lifetime

A connection is owned by a reactor and its hot TCP/HTTP state lives in that reactor's local slab. A received packet or stream segment is represented by a leased buffer from the relevant backend's pool. The HTTP parser borrows or references segments while they are valid and allocates temporary metadata from a request arena when needed. Long-lived response state or application data uses an explicitly chosen heap/domain. Response buffers stay leased until transmission or the relevant kernel/device completion makes them reusable; transport-level acknowledgment and retransmission ownership are separate when required by the protocol. Request cleanup reclaims only storage whose dependent operations have finished. Cross-core processing uses explicit transfer of data or leases, with a bounded remote-return path. When pools are exhausted, admission or asynchronous backpressure prevents uncontrolled heap growth. The hosted io_uring version follows the same ownership model while using the host kernel's socket and completion mechanisms; it must not import native TCP or DMA drivers merely to use HTTP.

This is an example, not a requirement that every request allocate an arena or use a pool. Small synchronous-in-memory operations, streaming bodies and long-lived multiplexed connections may need different lifetime strategies. All selected policies remain subject to pay-for-use verification.

## 8. Networking and modern protocols

Design the protocol cores for both native networking and hosted integration. A native network stack should be able to exchange frames with physical devices, VirtIO, Hyper-V, Linux AF_XDP or a simulated packet interface, while a hosted HTTP application can bypass that stack and use OS sockets directly.

| Area | Intended capabilities |
|---|---|
| Ethernet | VLANs, frame validation, multicast, packet metadata and optional hardware offloads |
| IP | IPv4/IPv6, routing, ICMP, PMTU discovery, fragmentation policy, neighbor discovery |
| Configuration | DHCPv4/v6, SLAAC, DNS and network-interface configuration |
| TCP | Window scaling, SACK, timestamps, ECN, SYN cookies, robust sequence arithmetic |
| TCP recovery | RACK/TLP, adaptive retransmission, configurable pacing |
| Congestion control | Modular Reno, CUBIC and BBR-family algorithms, subject to standards and research maturity |
| QUIC | v1/v2, streams, loss recovery, congestion control, migration, 0-RTT, datagrams |
| TLS | TLS 1.3, certificate validation, ALPN, resumption and standardized hybrid post-quantum options as applicable |
| HTTP | HTTP/1.1, HTTP/2, HTTP/3, WebSockets and WebTransport |
| DNS | Caching, DNSSEC validation, DoT, DoH and DoQ |
| Memory | Segmented data, pooled buffers, scatter/gather, zero-copy paths where possible |
| Packet scheduling | Flow fairness, pacing, prioritization and backpressure |

This is a capability roadmap, not a statement that every feature is implemented or that experimental proposals should be treated as standards. Maintain a dated standards register, including applicable RFCs, errata, interoperability constraints and extension status.

### 8.1 TCP and QUIC design

- Separate protocol state transitions from I/O, clocks, randomness and scheduling.
- Distinguish queued, transmitted, acknowledged, lost and retransmitted bytes or packets.
- Use explicit sequence-number types with wrapping arithmetic for TCP.
- Separate negotiated capabilities from active protocol state.
- Budget send, receive, reassembly and connection-state memory independently.
- Avoid requiring fixed large contiguous buffers per connection.
- Make congestion control, recovery and pacing replaceable behind carefully defined contracts.
- Test loss, duplication, reordering, zero windows, sequence wraparound, connection teardown, hostile peers and timer interactions.
- Support scalable per-core connection lookup and explicit flow-steering policies.

## 9. HTTP as a flagship standalone product

The HTTP implementation should be independently useful to application developers on conventional operating systems, including Linux with io_uring. Both client and server implementations should share protocol primitives where appropriate.

```mermaid
flowchart TD
    API[HTTP client and server APIs] --> H1[HTTP/1.1]
    API --> H2[HTTP/2]
    API --> H3[HTTP/3]
    H1 --> BS[Byte stream interface]
    H2 --> BS
    H3 --> QS[QUIC stream and connection interface]
    BS --> T[TLS or plaintext transport]
    T --> U[Linux io_uring sockets]
    T --> W[Windows IOCP sockets]
    T --> O[Other runtime adapters]
    T --> N[Native TCP]
    QS --> Q[Native or external QUIC implementation]
```

### 9.1 Design requirements

- No mandatory dependency on the project's executor, TCP, TLS or QUIC implementation.
- Portable incremental parsers with CPU-specialized SIMD fast paths for x86-64 and ARM64.
- HTTP/1.1 persistence and pipelining with explicit ordering and retry semantics.
- HTTP/2 and HTTP/3 multiplexing, stream limits, flow control and prioritization.
- Connection pooling that understands protocol versions, origin/coalescing rules, negotiated capabilities and stream capacity.
- Streaming bodies, trailers, cancellation and segmented/leased data.
- Minimize copies and allocations without permitting unbounded retention of pooled memory.
- Explicit limits on header sizes, field counts, request bodies, streams, compression state and connection resources.
- Robust handling of ambiguous framing, request smuggling, compression abuse, malformed input and slow peers.
- Transparent handling of backpressure from application consumers to underlying transports.
- Runtime-specific integration through adapters rather than mandatory runtime dependencies.
- Independently benchmark parsing, protocol state, transport overhead and end-to-end client/server workloads.

Linux io_uring support should be a first-class backend, including modern facilities where supported by the kernel, hardware and configuration. The HTTP API must not require their availability. In particular, multishot operations, registered buffers and zero-copy receive should be capability-negotiated and have correct fallback paths.

### 9.2 Unified logical HTTP connection and request model

| Abstraction | Contract |
|---|---|
| `HttpConnection` | A logical endpoint with capacity for one or more concurrent request exchanges and configurable queued exchanges; queue capacity may be zero for direct admission. Capacity can temporarily be zero under flow control or draining. |
| `Http1Connection` | One HTTP/1.1 byte-stream connection, sequential or optionally pipelined; responses remain ordered. |
| `Http2Connection` | Multiplexed HTTP/2 request streams sharing a connection, HPACK state and connection flow control. |
| `Http3Connection` | Multiplexed HTTP/3 request streams over QUIC; QPACK and QUIC stream limits apply. |
| `HttpPooledConnection` | Itself an `HttpConnection`, pooling one or more homogeneous or mixed-protocol connections; admits requests, selects eligible connections and manages capacity. |
| `HttpRequest` | Live logical bidirectional request/response exchange, not just method/URI/header metadata. A queued request may not yet have a physical connection or wire stream ID. |

Use a C++ concept rather than requiring a virtual base class. Separate immutable/reusable metadata from live request state. Client request admission and server request acceptance may use distinct capabilities with a common exchange surface. A request can expose headers, trailers, streaming data, deadlines, cancellation, progress and protocol-specific features. Preserve request and response independence where protocols allow it. Distinguish queued, admitted, wire-active, logically completed, cancelled/failed and backend resources released. Queueing is bounded and optional; apply backpressure rather than unbounded allocations.

```cpp
// Conceptual names and signatures, not a frozen API.
template<class C>
concept HttpConnection = requires(C& c, RequestMetadata m) {
    c.open_request(std::move(m)); // returns an awaitable admission result
};
using Direct = Http1Connection<TcpTransport, NoPipeline>;
using Pipelined = Http1Connection<TcpTransport, Pipeline<8>>;
using H2 = Http2Connection<TlsTransport>;
using Pool = HttpPooledConnection<H2, LocalPoolPolicy>;
using Negotiated = NegotiatedHttpConnection<TlsTransport>;
using Mixed = HttpPooledConnection<Negotiated, LocalPoolPolicy>;
```

Static types do not require virtual dispatch, a pool, heap allocation or mandatory shared ownership. Runtime ALPN/version selection can use a tagged union, type erasure or selected specialized loops. Pool dispatch should occur at admission rather than per byte. HTTP/3 uses a QUIC transport rather than a TLS byte stream; the negotiated type above stands for a policy supporting the appropriate transport variants, not HTTP/3 over TCP.

HTTP/1.1 pipelining is optional, requires ordered framing/responses and careful cancellation/draining; do not blindly replay requests that may have been processed. HTTP/2 observes peer concurrent stream limits and connection/stream windows; HTTP/3 observes QUIC stream limits and QPACK blocking. Both support protocol-appropriate reset and GOAWAY/draining. A pool must enforce origin, TLS identity, proxy, security and coalescing constraints. Reuse available multiplexed capacity before opening additional connections according to the selected policy; permit adaptive connection counts, latency/load-aware selection and protocol negotiation. Retry only when application policy, replayability, protocol state and request safety permit it. One connection failure should not invalidate unrelated pool members. Use per-core/NUMA shards and bounded cross-core submission, not a mandatory global lock.

### 9.3 Application-visible zero-copy exchanges

Expose borrowed header names/values and retained slices, and return movable body chunks. A header collection may retain a small number of backing leases and use offset/length references to avoid per-field atomic reference increments. Segmented header values may be represented by a view chain or selectively materialized. `HttpRequest` should allow callers to borrow, retain, detach, consume or forward data; its API must make invalidation and suspension boundaries clear. A reverse proxy must be able to move a body chunk into an outbound send operation without copying when compatible.

```cpp
Task<void> forward_body(auto& request, auto& destination) {
    while (auto chunk = co_await request.read_chunk()) {
        co_await destination.write(std::move(*chunk));
    }
    co_return;
}
```

This pseudocode omits error handling; production APIs must distinguish EOF, cancellation and failure and preserve ownership across partial sends. Test arbitrary packet/record splits, headers crossing segments, table eviction, cancellation, concurrent streams, retained slices, queue saturation and pool exhaustion. Measure cycles/request, bytes copied, retained backing bytes, allocations/refcount ops, pipeline and multiplexing capacity, admission latency and tail latency under overload.

## 10. Platform and hardware support

### 10.1 Deployment targets

| Target | Architecture | Boot / execution | Networking | Storage |
|---|---|---|---|---|
| Linux hosted | x86-64, AArch64 | Native process | io_uring sockets; optional packet adapters | io_uring |
| Windows hosted | x86-64; ARM64 candidate | Native process | IOCP | Overlapped I/O |
| KVM/QEMU | x86-64, AArch64 | UEFI or supported direct boot | VirtIO-net | VirtIO-blk |
| Hyper-V | x86-64 initially | Generation 2 UEFI VM | VMBus / NetVSC | VMBus / StorVSC |
| x86-64 physical hardware | x86-64 | UEFI | Selected PCIe NIC drivers | NVMe initially |
| AWS EC2 Nitro | x86-64, AArch64 as available | Provider-specific image/boot contract | ENA where exposed | NVMe EBS/instance store where exposed |
| Azure VMs | x86-64, AArch64 as available | Supported VM generation/image contract | Synthetic VMBus; MANA or other accelerated NICs as exposed | Synthetic or NVMe as exposed |
| AArch64 bare metal | AArch64 | UEFI or board firmware | Selected PCIe/SoC drivers | NVMe/SD as available |
| Raspberry Pi Zero 2 W | AArch64 | Raspberry Pi firmware | Wi-Fi firmware/driver or USB adapter | microSD |
| RP2350 | Arm Cortex-M33 or Hazard3 RISC-V | ROM boot/flash image | External NIC/radio as equipped | Flash; optional SD |
| ESP32 families | Xtensa or RISC-V by SoC | ROM/vendor boot format | Wi-Fi/Ethernet as equipped | SPI flash; optional SD |
| Raspberry Pi 3 Model B | AArch64 | Raspberry Pi firmware | USB Ethernet | SD/USB as supported |
| Raspberry Pi 4 Model B | AArch64 | Raspberry Pi firmware/EEPROM | Broadcom GENET | SD/USB as supported |
| Raspberry Pi 5 | AArch64 | Raspberry Pi firmware/EEPROM | RP1 Ethernet | SD/USB/NVMe as supported |
| Hosted simulation | Host-supported architecture | Native process | Virtual packet network | Virtual block devices |

Other targets such as macOS, VMware, Xen, cloud microVMs, SR-IOV and confidential VMs are candidates rather than committed initial deliverables.

### 10.2 Native platform responsibilities

- Boot and firmware handoff; normalize and validate physical memory maps.
- CPU initialization, exception handling, optional MMU/MPU/page tables and optional multicore startup.
- Architecture-specific atomics, memory ordering and cache maintenance.
- Interrupt controllers, interrupt routing and device notification.
- PCI/PCIe, ACPI, device trees and other hardware discovery mechanisms.
- DMA address mapping, alignment, cache coherency and IOMMU support where available.
- Monotonic and wall-clock time, timer interrupts and entropy sources.
- Device lifecycle, feature negotiation, reset, shutdown and error handling.
- Boot-image generation, diagnostic channels and application lifecycle.

Do not expose x86-specific assumptions in generic interfaces. ARM64 memory ordering, noncoherent DMA, different page sizes, interrupt-controller variations and devices with constrained addressability should be included in early design reviews.

### 10.3 Raspberry Pi targets

All four requested Pi computer boards use ARM64-capable quad-core CPUs. Zero 2 W has no onboard Ethernet; Wi-Fi or USB Ethernet requires suitable drivers and firmware. The other three present substantially different I/O architectures.

| Hardware | Pi 3B (not 3B+) | Pi 4B | Pi 5 |
|---|---|---|---|
| SoC | BCM2837 | BCM2711 | BCM2712 |
| CPU | Cortex-A53 | Cortex-A72 | Cortex-A76 |
| Onboard Ethernet | 100 Mbps | 1 Gbps | 1 Gbps |
| Ethernet architecture | USB LAN9514 | Broadcom GENET | RP1 MACB/GEM-family Ethernet |
| Interrupt architecture | BCM legacy/local controllers | GIC-400 | GIC-400 and RP1 interrupt plumbing |
| Major driver challenges | USB host and Ethernet class/device support | GENET, DMA and SoC peripherals | RP1, PCIe, interrupt routing and DMA |

Board-level details and exact controller programming requirements must be verified against the relevant hardware documentation and revisions before implementation.

Raspberry Pi support is not simply a matter of compiling for AArch64. It requires board-specific boot, memory, clock, interrupt and device support. Early ARM64 prototypes on QEMU and at least one physical Pi should validate abstractions long before all four board ports are complete.

### 10.4 Hypervisors

KVM/QEMU with VirtIO is a useful first VM target because it offers well-defined virtual devices and convenient debugging. Hyper-V is a separate first-class target and requires guest-side implementations of its synthetic device protocols, including hypercalls, SynIC, VMBus and NetVSC, with StorVSC as needed. Guest timekeeping should use appropriate platform clock capabilities.

VirtIO and Hyper-V drivers must handle feature negotiation, host resource limits, device reset, disconnect and in-flight operation lifetime. The hypervisor is not assumed to provide every optional feature.

### 10.5 Microcontrollers, cloud and hardware capability boundaries

Support a spectrum rather than a mandatory uniform HAL. An RP2350 application may use only static coroutine frames, GPIO, PIO, DMA and timers, without MMU, heap, networking, PCIe, storage or multicore. ESP32 is a family: select the actual CPU, atomics, radio, clock, flash, memory placement and vendor firmware contracts per part. No assumption that every target has cache-coherent DMA, 64-bit lock-free atomics or full C++23 library support. MCU and single-board targets require explicit ROM/firmware dependencies, linker maps, memory regions, interrupt-safe access and power management. Wi-Fi/radio firmware may be unavoidable external dependencies; the from-scratch goal does not imply replacing proprietary ROM or firmware.

Cloud deployment requires more than a hypervisor driver: image import/boot formats, metadata and network configuration, DHCP, time/entropy, diagnostics, disk flush semantics, resets, suspend/migration and provider-specific capabilities. Treat AWS ENA/NVMe and Azure VMBus/MANA as separately selectable driver packages. Validate against real VM sizes and cloud image acceptance requirements; no claim of universal cloud support. Firecracker, Xen, VMware, GCP and other platforms are future candidates. Official target references are listed below.

Define narrow independent capability interfaces for CPU, interrupts, clocks, DMA, MMU/MPU/IOMMU, PCIe, USB, SPI, I2C, SDIO, GPIO, PIO, PWM, UART, CAN, Ethernet/Wi-Fi, flash and block storage. Use compile-time concepts and policies for fixed hardware, optional runtime discovery for unknown hardware and adaptive batching/polling/queue selection where warranted. Keep advanced offloads available without forcing minimal devices to emulate them. A driver can be used independently of the bootable application distribution, including hosted device access where permitted.

### 10.6 Storage and filesystems

Independent block-device, raw-flash, partition, filesystem and optional virtual filesystem libraries. Direct applications may bypass VFS and even filesystems entirely. NVMe supports submission/completion queues, PRP/SGL where supported, DMA and per-core locality; implement optional AHCI, SD/eMMC, USB mass storage, VirtIO-blk and StorVSC separately. Raw flash needs erase/program granularity, wear handling and power-loss contracts distinct from block devices.

| Library | Scope |
|---|---|
| `block`, `flash` | Separate async I/O capabilities; alignment, partial completion, flush/durability, discard where supported |
| `partition` | GPT/MBR and validated partition bounds |
| `fat`, `exfat` | Independently usable FAT12/16/32 and exFAT implementations for boot/removable media; robust allocation, directory and crash behavior |
| `littlefs-compatible` | Candidate for constrained flash and power-loss recovery, subject to format verification |
| `ext4`, `iso9660`, `ntfs` | Later interoperability candidates, read-only first where appropriate |
| `vfs`, `cache`, `integrity`, `encryption` | Optional composition; never mandatory for raw block I/O or statically selected filesystem |

Use caller-owned/leased buffers, scatter/gather, bounded caching, explicit flush and ordering semantics, allocation locality and storage backpressure. Test corrupted on-disk structures, short writes, reset/power-loss fault injection, write amplification, durability and interoperability. Do not claim a non-journaled format provides transactional durability by itself.

## 11. Application developer experience

A developer should be able to write ordinary coroutine-based C++23 without managing interrupts or DMA directly. The same application logic can be compiled against a hosted or native composition root. A standalone HTTP library consumer need not link the platform runtime.

```cpp
// Conceptual API; Task and framework types are project libraries.
Task<Response> handle(HttpRequest& request) {
    if (request.path() == "/health")
        co_return Response::ok("Healthy");
    co_return Response::ok("Hello, world!");
}

template<class Platform>
Task<void> app(Platform& platform) {
    auto listener = co_await platform.listen(8080);
    co_await HttpServer{std::move(listener)}.serve(handle);
}
```

Use ordinary named coroutine functions (avoid temporary coroutine closure lifetime pitfalls). The hosted `main` or native entry point constructs selected providers, starts the executor and owns task lifetimes. Error handling is omitted in this sketch, not in production. Profile-specific task/frame allocation and exception policies are independent of the HTTP protocol logic.

Proposed CMake presets and build tooling:

```sh
cmake --preset linux-uring
cmake --build --preset linux-uring
cmake --preset kvm-x86_64
cmake --build --preset kvm-x86_64
cmake --preset rp2350-arm
cmake --build --preset rp2350-arm
```

These commands are illustrative; presets and image packaging tools have yet to be implemented. Hosted output is a conventional executable, VM output is an appropriate bootable image, and MCU output is a flashable target-specific image. One source tree does not imply one executable for all machines.

## 12. Production operability and security

The integrated runtime must address one of the most significant practical criticisms of unikernels: production debugging and operations without a conventional guest OS.

| Subsystem | Diagnostics |
|---|---|
| Boot | Stage timings, initialization failures, platform capabilities |
| Executor | Task trees, wake sources, wait reasons, queue times, stalls |
| CPU | Per-core utilization, performance counters, sampling and profiling |
| Memory | Allocation profiles, high-water marks, fragmentation, pool pressure |
| TCP/QUIC | Connection state, RTT, loss, retransmission, congestion and pacing |
| HTTP | Request tracing, queue time, stream state, latency distributions |
| NIC | Queue occupancy, drops, DMA errors, offload and interrupt statistics |
| Storage | IOPS, latency, throughput, outstanding requests, device faults |
| Platform | Device resets, clock state, hardware exceptions, hypervisor events |

Provide bounded telemetry, configurable overhead, external collection and an out-of-band diagnostic path (serial, hypervisor console or suitable management channel). Debugging the network stack must not require that the network stack itself is functional. Consider crash dumps, watchdogs, image rollback, graceful drain, configuration and secret provisioning, and external orchestration.

A single-address-space privileged application has a substantial fault domain. Memory safety does not automatically provide process isolation or protect against every driver memory-safety bug. Establish an explicit threat model covering remote attackers, malicious protocol inputs, memory-unsafe code, DMA, compromised firmware or hosts, key handling and operational access. Where supported, apply page permissions, W^X, guard pages, IOMMU isolation and other hardware protections. Use cryptographically secure entropy, validated time where required, established cryptographic primitives, constant-time implementations and independent audits before declaring security-sensitive components production-ready.

## 13. Research program: learn from existing projects

Research is part of the engineering workflow, not a one-time survey. Existing projects should be examined for architectural successes as well as mistakes, bugs, trade-offs, user frustrations and unmet needs. A reported defect is not necessarily an inherent architectural flaw; verify reproduction, context and resolution before drawing conclusions.

### 13.1 Priority research subjects

| Project | Research focus |
|---|---|
| [Hermit](https://github.com/hermit-os/kernel) | Rust unikernel design, multicore startup, portability, compatibility trade-offs |
| [Unikraft](https://github.com/unikraft/unikraft) | Component specialization, boot, configuration, platform and device lifecycle |
| [MirageOS](https://github.com/mirage/mirage) | Type-driven composition and application-specific images |
| [OSv](https://github.com/cloudius-systems/osv) | Server unikernels and compatibility costs |
| [Theseus](https://github.com/theseus-os/Theseus) / [ArceOS](https://github.com/arceos-org/arceos) | Rust-native modular systems, isolation and recovery |
| [Embassy](https://github.com/embassy-rs/embassy) | Bare-metal async execution, timers, synchronization and task allocation |
| [Tokio](https://github.com/tokio-rs/tokio) | Async ergonomics, fairness, cancellation, shutdown and instrumentation |
| [Seastar](https://github.com/scylladb/seastar) | Shared-nothing multicore execution, scheduling groups, stalls and resource allocation |
| [Glommio](https://github.com/DataDog/glommio) / [Monoio](https://github.com/bytedance/monoio) | Thread-per-core Rust execution, io_uring and remote wakeups |
| [Compio](https://github.com/compio-rs/compio) | Cross-platform completion I/O, cancellation and buffer ownership |
| [liburing](https://github.com/axboe/liburing) | io_uring operation semantics, features and compatibility |
| [smoltcp](https://github.com/smoltcp-rs/smoltcp) | OS-independent TCP/IP, state machines, reassembly and embedded trade-offs |
| [Linux](https://github.com/torvalds/linux) / [FreeBSD](https://github.com/freebsd/freebsd-src) | Mature TCP/IP, congestion algorithms, drivers and edge cases |
| [DPDK](https://github.com/DPDK/dpdk) / [F-Stack](https://github.com/F-Stack/f-stack) | High-throughput userspace networking, DMA, queues and packet pools |
| [SPDK](https://github.com/spdk/spdk) | Async storage, NVMe, polling and ownership |
| [Hyper](https://github.com/hyperium/hyper) / [h2](https://github.com/hyperium/h2) | HTTP runtime independence, flow control and protocol APIs |
| [curl](https://github.com/curl/curl) / [nginx](https://github.com/nginx/nginx) / [HAProxy](https://github.com/haproxy/haproxy) / [Envoy](https://github.com/envoyproxy/envoy) | HTTP interoperability, proxying, pooling, operational limits and production performance |
| [.NET runtime](https://github.com/dotnet/runtime) / [ASP.NET Core](https://github.com/dotnet/aspnetcore) | HttpClient, protocol negotiation, Kestrel, client/server ergonomics and performance |
| [Quinn](https://github.com/quinn-rs/quinn) / [s2n-quic](https://github.com/aws/s2n-quic) | QUIC state separation, recovery, interoperability and performance |
| [Rustls](https://github.com/rustls/rustls) | TLS state machines, provider interfaces, safety and cryptographic agility |
| [OpenVMM](https://github.com/microsoft/openvmm) | Hyper-V protocols and virtualization implementation reference (not a ready-made guest driver library) |
| [Circle](https://github.com/rsta2/circle) | Bare-metal Raspberry Pi support and differences across board generations |
| [U-Boot](https://github.com/u-boot/u-boot) / [EDK II](https://github.com/tianocore/edk2) | Firmware interfaces, initialization and hardware discovery |
| [Rust Raspberry Pi tutorials](https://github.com/rust-embedded/rust-raspberrypi-OS-tutorials) | ARM64 bare-metal Rust, interrupts and memory management |

Additional research subjects for memory and concurrency (candidate investigations, not audited findings): jemalloc, mimalloc, TCMalloc, snmalloc, rpmalloc, Linux SLUB and page allocators, Crossbeam, Folly, and allocator and queue implementations in DPDK, SPDK and Seastar. Review source, issue histories, allocator design papers and user reports for fragmentation, remote-free contention, memory retained by thread caches, allocator shutdown, reclamation delays, false sharing, fairness, NUMA imbalance and behavior under sustained memory pressure. Investigate both successes and failures before selecting algorithms; do not adopt these projects as core implementation dependencies.

Additional C++23-focused research leads (not completed audits): [Seastar](https://github.com/scylladb/seastar) for shard-local execution, [Asio](https://github.com/chriskohlhoff/asio) for cancellation and executor association, [libunifex](https://github.com/facebookexperimental/libunifex) and [stdexec](https://github.com/NVIDIA/stdexec) for structured asynchronous composition (not required C++23 facilities), [cppcoro](https://github.com/lewissbaker/cppcoro) for coroutine lifetime and synchronization patterns, [Folly](https://github.com/facebook/folly) for coroutine and buffer ownership, [Boost.Beast](https://github.com/boostorg/beast) and [nghttp2](https://github.com/nghttp2/nghttp2) for protocol APIs and flow control, [Circle](https://github.com/rsta2/circle), [Zephyr](https://github.com/zephyrproject-rtos/zephyr), [Pico SDK](https://github.com/raspberrypi/pico-sdk) and [ESP-IDF](https://github.com/espressif/esp-idf) for native/embedded target constraints. Retain Rust projects as cross-language research subjects; do not make them implementation dependencies.

Primary reference starting points: [C++23 working draft N4950](https://www.open-std.org/jtc1/sc22/wg21/docs/papers/2023/n4950.pdf), [RFC 9293 TCP](https://www.rfc-editor.org/rfc/rfc9293), [RFC 9110 HTTP semantics](https://www.rfc-editor.org/rfc/rfc9110), [RFC 9112 HTTP/1.1](https://www.rfc-editor.org/rfc/rfc9112), [RFC 9113 HTTP/2](https://www.rfc-editor.org/rfc/rfc9113), [RFC 9114 HTTP/3](https://www.rfc-editor.org/rfc/rfc9114), [RFC 9000 QUIC](https://www.rfc-editor.org/rfc/rfc9000), [RFC 9204 QPACK](https://www.rfc-editor.org/rfc/rfc9204), [RFC 8446 TLS 1.3](https://www.rfc-editor.org/rfc/rfc8446), [AWS Nitro](https://docs.aws.amazon.com/ec2/latest/instancetypes/ec2-nitro-instances.html), [Azure MANA](https://learn.microsoft.com/en-us/azure/virtual-network/accelerated-networking-mana-overview), [Pi Zero](https://www.raspberrypi.com/documentation/computers/zero.html), [RP2350](https://www.raspberrypi.com/documentation/microcontrollers/microcontroller-chips.html), [ESP32 family comparison](https://docs.espressif.com/projects/esp-idf/en/v5.0/esp32/hw-reference/chip-series-comparison.html). These are references for design verification, not evidence of support already implemented.

### 13.2 What to examine

For each relevant project, review architecture documents, actual implementation source, open and closed issues, bug-fix PRs, breaking API changes, design discussions, feature requests, security advisories, performance regressions, benchmarks, production incidents and community discussions. Record project version or commit, source location, issue status, publication or observation date, reproduction and related fixes where available.

Look for repeated failure patterns, missing capabilities, workarounds users implement themselves, abandoned designs, maintainability costs, operational friction and successful optimizations. Prioritize requests by demonstrated impact, recurrence, relevance to target users and feasibility rather than issue vote counts alone.

Respect source licenses. The projects are research references and independent test/benchmark targets, not code to copy into from-scratch implementations.

### 13.3 Initial investigation leads

These links and themes were identified in the preceding project discussion. They are a starting research backlog, not a newly verified or exhaustive source audit. Issue titles, status, descriptions, affected versions and fixes must be checked against primary sources before relying on specific claims.

| Investigation lead | Candidate requirement or question |
|---|---|
| smoltcp issues [#1228](https://github.com/smoltcp-rs/smoltcp/issues/1228), [#1227](https://github.com/smoltcp-rs/smoltcp/issues/1227), [#1231](https://github.com/smoltcp-rs/smoltcp/issues/1231), [#1261](https://github.com/smoltcp-rs/smoltcp/issues/1261), [#1221](https://github.com/smoltcp-rs/smoltcp/issues/1221) | Investigate sequence arithmetic, handshake options, ACK validation, FIN processing and liveness under loss. |
| Seastar reactor and scheduling-group implementation | Bound cooperative work and detect reactor stalls; examine memory-reclamation latency. |
| Embassy [#3109](https://github.com/embassy-rs/embassy/issues/3109), [#3334](https://github.com/embassy-rs/embassy/issues/3334) | Investigate targeted wakeups, fairness and task-allocation flexibility. |
| Tokio [#2716](https://github.com/tokio-rs/tokio/issues/2716), [#8255](https://github.com/tokio-rs/tokio/issues/8255) | Investigate readiness vs. completion interfaces and in-flight memory lifetime. |
| Compio [#604](https://github.com/compio-rs/compio/issues/604), [#796](https://github.com/compio-rs/compio/issues/796) | Investigate cancellation, buffer recovery and customizable pool APIs. |
| Hyper [#3110](https://github.com/hyperium/hyper/issues/3110) | Investigate HTTP runtime independence and interoperability. |
| Unikraft issues [#2000](https://github.com/unikraft/unikraft/issues/2000), [#1999](https://github.com/unikraft/unikraft/issues/1999), [#1992](https://github.com/unikraft/unikraft/issues/1992), [#1955](https://github.com/unikraft/unikraft/issues/1955), [#1996](https://github.com/unikraft/unikraft/issues/1996) | Investigate device feature negotiation, console backpressure, memory discovery, instruction compatibility and shutdown. |
| [Circle Pi 5 discussion](https://github.com/rsta2/circle/discussions/413) | Investigate RP1 and board-generation changes that affect portable driver abstractions. |
| Bryan Cantrill, [Unikernels are unfit for production](https://bcantrill.dtrace.org/2016/01/22/unikernels-are-unfit-for-production/) | Treat production diagnostics and operational recovery as first-class capabilities; examine counterarguments and newer implementations. |

### 13.4 Traceability from evidence to tests

Every significant finding should become a research record connected to a design decision, requirement and verification procedure.

```mermaid
flowchart LR
    A[Source / issue / incident] --> B[Verified observation]
    B --> C[Failure pattern or unmet need]
    C --> D[Requirement and design alternatives]
    D --> E[Architecture decision]
    E --> F[Implementation and regression test]
    F --> G[Measured outcome]
```

Example record:

```yaml
id: EXEC-001
title: Cooperative reactor starvation
status: research_required
sources:
  - https://github.com/scylladb/seastar
observation: Long-running cooperative tasks can delay unrelated work.
requirement: Runtime-controlled operations respect cooperative budgets;
  unyielding tasks are detectable with actionable diagnostics.
alternatives:
  - Cooperative quotas and explicit yield points
  - Dedicated compute cores
  - Bounded event batches
verification:
  - Run CPU-intensive tasks alongside network traffic and timers.
  - Measure scheduling delays, packet service delays and tail latency.
  - Confirm the runtime reports workloads that violate yield expectations.
acceptance: Set measured latency budgets after baseline benchmarking.
```

The research process should also identify potential users of individual libraries: embedded developers, hosted high-performance networking applications, appliance developers and operators. Their requirements should be captured separately from those of the integrated runtime.

## 14. Correctness and verification

C++23 requires explicit lifetime and memory-safety engineering. Run hosted ASan, UBSan, TSan (separate configurations where required), coverage-guided fuzzing, debug lease/generation checks, weak-memory tests and compiler/static-analysis checks; test native DMA and interrupt behavior on hardware. Treat use-after-free, out-of-bounds accesses, data races and coroutine lifetime errors as release blockers. Never infer correctness merely from RAII or a concept constraint.

### 14.1 Deterministic simulation

The same protocol implementations should run in native, hosted and simulated environments. Simulated execution should provide a controllable virtual clock, reproducible random seeds, deterministic event ordering and virtual network/storage devices.

Simulate large numbers of independent endpoints in one host process. Inject loss, duplication, corruption, reordering, variable latency, congestion, allocation failures, cancellation races, device resets, queue saturation and clock changes. Preserve seeds and event traces for replay.

Deterministic simulation does not replace true multicore or real-hardware testing; it complements them by making many rare interleavings reproducible.

### 14.2 Test strategy

- Unit and property tests for protocol state transitions, data structures and algorithms.
- Differential and interoperability tests against established independent implementations.
- Standards conformance and published test vectors, including cryptographic vectors.
- Coverage-guided fuzzing of parsers, protocol transitions and malformed device responses.
- Model checking of synchronization, waker registration, memory reclamation and operation cancellation.
- Host-side sanitizers and memory-model checking where supported.
- QEMU and Hyper-V integration tests, then physical-machine and Raspberry Pi testing.
- Real-hardware DMA, cache coherency, interrupt and reset tests.
- Long-running soak tests, resource leak detection and overload recovery tests.
- Failure injection for memory exhaustion, storage faults, invalid time and unavailable entropy.
- Benchmark regression tracking with reproducible configurations and confidence intervals.

## 15. Performance engineering

Measure performance against mature, appropriately optimized alternatives, including tuned Linux networking, io_uring, Seastar, DPDK-based systems and other standalone HTTP implementations. Avoid comparing an optimized specialized implementation against an untuned general-purpose baseline.

The following are aspirational investigation targets, not measured results or release commitments.

| Metric | Candidate target |
|---|---|
| Runtime entry to minimal application ready | Under 10 ms on suitable hardware |
| Cold VM launch to HTTP readiness | Under 100 ms where firmware and host permit |
| Minimal single-core runtime overhead | Investigate under 2 MiB, with explicit accounting boundaries |
| Concurrent connections | One million or more on appropriately provisioned servers |
| Aggregate networking | Investigate line-rate 100 GbE and beyond across multiple cores |
| Core scalability | Near-linear for suitably sharded workloads |
| Global locks | None on core-local steady-state networking paths where feasible |
| General-purpose heap allocations | Avoid in established hot paths where feasible |
| Idle CPU | Near zero in interrupt-driven configurations |
| Latency | Competitive p50/p95/p99/p99.9 against tuned alternatives |

Measure boot stages separately: VM creation or firmware startup, runtime entry, hardware initialization, network address acquisition and application readiness. Evaluate throughput and latency under sustained load, overload, connection churn, TLS handshakes, long-lived connections, memory pressure and loss. Track bytes per connection, copies per operation, cycles per byte/request, cache misses, cross-core traffic, power and recovery time.

Use representative x86-64 and ARM64 hosts, including small Raspberry Pi systems and larger NUMA servers. Hardware-specific fast paths must preserve correctness on the portable baseline implementation.

### 15.1 Pay-for-use verification

Every significant feature must have an auditable cost model. Test the minimal configuration and a representative feature-enabled configuration, with both active and inactive runtime use where applicable.

| Metric | Verification approach |
|---|---|
| Executable footprint | Compare stripped binary sections, link maps, symbols and reachable dependencies; inspect feature-specific initialization roots. |
| Object footprint | Assert or report `size_of` and alignment for relevant connection, stream, task and buffer types on supported architectures. |
| Allocation | Count allocations, bytes allocated and peak live memory for representative operations; account for pools and deferred reclamation. |
| CPU and latency | Measure cycles, throughput, tail latency, instructions, branches, cache misses and cross-core traffic against equivalent semantics. |
| Startup and idle | Verify omitted services never initialize and generate no timers, worker activity, device discovery or periodic polling. |
| Synchronization and copying | Inspect representative optimized code paths and instrument copies, atomics, locks and wakeups as appropriate. |
| Coroutine costs and correctness | Frame bytes/allocations, resume/suspend cost, symmetric transfer stack depth, inline completion, cancellation races and static-frame exhaustion |
| Buffer ownership | Bytes copied, retained backing bytes, refcount operations, pool occupancy, remote transfers and DMA lifetime |
| Build configuration | Check minimal/default/full feature profiles, independent library builds and realistic downstream link/configuration scenarios. |

Use reproducible compiler versions, target CPU settings and optimization profiles. Compare like-for-like deployments with equivalent security and correctness guarantees. Binary differences alone do not prove that a disabled feature has a cost, because compiler layout can change; investigate meaningful differences with symbol and code inspection. Establish quantitative regression budgets after baseline measurement, and require a documented justification when an unused-feature cost cannot be eliminated.

Pay-for-use tests are release gates, not optional benchmark reports. A new capability is incomplete until its non-user impact has been evaluated.

### 15.2 Locality, synchronization and allocation release gates

Evaluate representative single-core, SMT, multicore and multi-node configurations, including small ARM64 boards and large servers. Record CPU and memory topology, affinity, compiler, allocation policy, device/queue placement, workload, instrumentation overhead and supported performance counters. Distinguish real hardware from simulated and virtual topology; unavailable PMU events must be reported rather than estimated as measurements.

| Dimension | Verification |
|---|---|
| Cache and TLB behavior | Cycles per operation, L1/LLC misses, instruction-cache misses, TLB misses and working-set sweeps where measurable. |
| False sharing/coherence | Contended cache-line analysis, cache-to-cache transfers, per-core counter/layout comparisons, scaling with independent writers. |
| NUMA | Local/remote allocation and access, memory bandwidth, node balance, NIC locality, skewed flow and cross-node transfer costs. |
| Synchronization | Lock wait/hold times, CAS retry counts, wakeups, queue depth, reclamation lag, tail latency and fairness under contention. |
| Allocation and pooling | Alloc/free latency, live versus retained memory, peak RSS or native memory use, fragmentation, cache/pool hit rates, remote-free backlog, pinned memory and refill/trim cost. |
| Backpressure | Bounded queues and pool exhaustion, cancellation, slow consumers, allocation failure, recovery under load and rejection behavior. |
| Lifecycle | Cross-core return, outstanding I/O during shutdown, delayed reclamation, pool reset, long-running churn and heap teardown. |

Use allocation traces with varied sizes and lifetimes, compare pooled and unpooled baselines, test cold start as well as warm steady state, and test skewed loads rather than only evenly distributed synthetic work. Report throughput together with p99/p99.9 latency and memory cost. Use PMU profiling and cache-line analysis tools on hosted systems when available and low-overhead counters or external measurements on native platforms. Investigate unexplained regressions before release. Choose quantitative budgets after collecting reproducible baselines; no blanket performance claim is made for a specific allocator or synchronization algorithm.

## 16. Proposed development roadmap

The sequencing below is provisional. Hosted development enables mature diagnostics and early standalone releases, while early native prototypes prevent hosted-only assumptions from becoming entrenched.

| Phase | Deliverable / validation |
|---|---|
| 0 | Research register, architectural decision process, threat model, benchmark baselines, library dependency rules, locality/ownership contracts and pay-for-use acceptance criteria |
| 1 | Buffer primitives, initial heap/pool/arena interfaces, I/O operation contracts, clock abstractions, deterministic simulation and cancellation tests |
| 2 | Standalone Linux io_uring backend and cooperative executor, with bounded task and I/O resources, locality-aware allocation and multicore stress tests |
| 3 | Independently shippable HTTP/1.1 client and server on Linux, including interoperability and load testing |
| 4 | In parallel: minimal RP2350 coroutine/GPIO/timer profile, x86-64 KVM and AArch64 boot, memory, interrupts, DMA and core startup prototypes |
| 5 | Ethernet, IP, UDP and TCP cores; hosted packet interface and simulated multi-endpoint tests |
| 6 | VirtIO networking and integrated bootable web application on KVM/QEMU |
| 7 | Independent crypto, X.509 and TLS components; interoperability, security review and TLS integration |
| 8 | Hyper-V, AWS/Azure device paths, selected physical NICs, Raspberry Pi Zero 2 W/3B/4B/5 and ESP32 bring-up |
| 9 | HTTP/2, QUIC and HTTP/3; advanced congestion control, connection pooling and protocol capabilities |
| 10 | NVMe, SD/flash, FAT32/exFAT and other storage, remaining hardware ports, advanced multicore/NUMA tuning (locality requirements already apply to earlier phases), production hardening |

Each phase should produce usable and testable library releases or clearly documented experimental milestones. Full HTTP and networking capabilities need not wait for every physical device port, and hardware development can proceed alongside protocol work.

An early constrained-system milestone is an RP2350 application using bounded coroutine-frame storage, timers and GPIO with no mandatory heap or OS. The first integrated HTTP milestone is a single application serving HTTP on Linux and as a bootable KVM/QEMU guest using the same HTTP library. The broader portability milestone adds Hyper-V, x86-64 bare metal and all four requested Pi boards, with verified native networking and diagnostic access.

## 17. Independent release criteria

A substantial component is not considered independently shippable merely because it has a separate library target.

- Documented standalone purpose and stable public API appropriate to its maturity.
- Independent build, test and benchmark commands.
- Standalone examples with no unnecessary platform dependencies.
- Published supported targets, features, compatibility and limitations.
- Conformance, fuzz, regression and performance tests appropriate to the component.
- Documented low-level safety invariants, resource ownership and cancellation contracts.
- Independent semantic versioning, changelog and release notes.
- Clear licensing, security-reporting process and dependency policy.
- Evidence-backed architecture decisions and reproducible benchmarks.
- Integration testing against other ecosystem components without forcing lockstep releases for all consumers.
- A documented pay-for-use contract, minimal feature profile, and tests for disabled-feature footprint and enabled-but-inactive costs.
- No unexplained allocations, copies, synchronization, initialization or recurring work introduced by capabilities outside the selected configuration.
- A documented ownership and allocation model, including expected hot data layout, alignment, sharing, synchronization and allocation lifetimes where applicable.
- Verified contention behavior, async cancellation, pool/heap exhaustion, reclamation and scaling tests for shared or allocation-heavy components. Locality and NUMA performance must be measured on applicable targets; unavailable hardware and counters must be disclosed.

Security-sensitive and privileged components require additional release gates and independent review. Experimental releases must be identified as such.

## 18. Suggested repository organization

```text
workspace/
  CMakeLists.txt
  cmake/
  libraries/
    buffer/
    allocators/
    pools/
    topology/
    async-io/
    uring/
    executor/
    sync/
    time/
    tcp/
    quic/
    tls/
    http/
    block/
    fat/
    exfat/
    ...
  hal/            (decision 0025: every OS, device and machine backend)
    linux/
    virtio/
    vmbus/
    nvme/
    sd/
    flash/
    ena/
    mana/
    ethernet/
    usb/
  platforms/
    x86-uefi/
    arm-qemu/
    hyperv/
    rpi-zero2w/
    rp2350/
    esp32/
    aws/
    azure/
    rpi3b/
    rpi4b/
    rpi5/
  examples/
    hosted-http-client/
    hosted-http-server/
    bootable-web-app/
  tests/
    conformance/
    interoperability/
    simulation/
    integration/
  benchmarks/
  research/
    projects/
    protocols/
    hardware/
    community/
    benchmarks/
    failure-patterns/
  design/
    principles.md
    architecture.md
    requirements.md
    threat-model.md
    performance-targets.md
    decisions/
  tools/
    image-builder/
    test-runner/
```

## 19. Open architectural decisions

These decisions require research, prototyping or explicit project direction rather than premature commitments:

| Question | Considerations |
|---|---|
| Coroutine ABI and frame policy | Task/promise contract, frame allocation, cancellation, affinity, exception/no-exception behavior, compiler coverage and interop |
| Native I/O API shape | Owned buffers, leased buffers, multishot streams, bidirectional concurrency, cancellation and generic vs. erased interfaces |
| Shared buffer model | Reference counting, pool leases, segmentation, DMA lifetime, cross-core return and NUMA locality |
| Runtime scheduling | Locality versus load balancing; task migration; fairness; stall detection and CPU-intensive workloads |
| Timer architecture | Timing wheels versus heaps or hybrids; precision, memory footprint and cancellation |
| Platform abstraction | Boot and CPU interfaces, MMU/page sizes, DMA mapping/coherency and interrupt ownership |
| First physical NICs | Documentation, accessibility, offloads, queue counts and test hardware |
| Storage model | Block interfaces, persistence guarantees, filesystem or object-store scope |
| Crypto provider contracts | Independent implementations, constant-time guarantees, hardware acceleration and external interoperability adapters |
| Standard library compatibility | Optional hosted adapters and freestanding C++23 ergonomics without a mandatory POSIX emulation layer |
| Deployment and operations | Configuration, secrets, image formats, updates, crash recovery, external management and isolation |
| Release topology | Build target boundaries, library naming, versioning, licensing and contribution policy |
| Feature composition and cost budgets | Library split versus CMake options and policy templates, static versus dynamic policies, code size trade-offs, and measurable regression thresholds for minimal deployments |
| Allocation API and heap topology | Stable caller-supplied allocation interfaces, page providers, per-core/node/subsystem heaps, remote free routing, budgets and trimming. |
| Shared-state and reclamation policy | Fine-grained locks versus lock-free algorithms, SPSC/MPSC queues, read-mostly publication, cancellation and reclamation bounds. |
| Locality policy | Cache-line layout, topology discovery, NUMA fallback, SMT placement, queue affinity, migration and cache-footprint trade-offs. |
| Benchmark commitments | Quantitative release thresholds based on baseline data, hardware and use cases |

## 20. Definition of success

The project succeeds when an application developer can write idiomatic coroutine-based C++23, use the HTTP stack on Linux with io_uring, and deploy the same application logic as a bootable image on supported virtual or physical hardware without installing a guest OS.

It also succeeds when developers who have no interest in bare-metal execution choose individual libraries because they offer competitive performance, robustness, modern features, understandable APIs and excellent diagnostics.

The integrated platform should be evidence that the independently developed libraries compose efficiently, not the reason those libraries must exist. A minimal deployment must remain minimal even as the ecosystem grows; additional capabilities must not silently burden existing users who do not select them. Scalability must be demonstrated through locality-aware measurements, bounded memory consumption, contention analysis and predictable behavior under overload, not inferred from the absence of an OS or the presence of lock-free data structures.

---

**Source and verification note:** This revision uses the accessible locality-focused Markdown and subsequent conversation decisions. The completed Deep Research widget reports that it produced a consolidated Rust document, but its actual Markdown bytes and full report are not present in this runtime. Research findings from that unavailable document are not represented as verified or carried over verbatim; the existing investigation leads are preserved. No implementation or benchmark is claimed.

**Document scope:** This document consolidates the preceding project discussion and proposed architecture. It is a vision and initial design specification, not an implementation, completed source audit, validated benchmark report or final set of API contracts. The research leads, hardware programming details and standards feature lists require verification before they become binding engineering requirements. Library names, release sequence, performance targets and example APIs are proposals rather than decisions explicitly made by the project owner.
