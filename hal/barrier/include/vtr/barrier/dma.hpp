// Ordering between the CPU and a bus-master device (decision 0095): the one idiom every
// driver with DMA rings uses. The device reads and writes rings and buffers in Normal
// memory and is told about them through Device-memory registers (a doorbell, a tail).
//
//   dma_wmb()  earlier stores before later stores: what the device will read before the
//              word, index or doorbell that hands it over.
//   dma_rmb()  earlier loads before later loads and stores: the word, index or status
//              that says the device is done before reading what it wrote; and what the
//              CPU read from a slot or buffer before the store that hands it back.
//   dma_mb()   everything before everything: a store, then a load that decides what to
//              do next (whether the device needs a notification or a restart).
//
// The instructions are Linux's dma_wmb/dma_rmb/dma_mb, which its writel/readl use too:
//   AArch64   dmb oshst, dmb oshld, dmb osh. A bus master is an observer in the
//             outer-shareable domain, not the inner one the CPUs share, so the C++
//             fences (dmb ish, ishld) do not order for it; a DMB orders Normal and
//             Device accesses alike for the observers of the domain it names. A DSB is
//             not needed: nothing waits for completion, only for order.
//   x86-64    a compiler barrier for the first two (stores are not reordered with
//             stores, nor loads with loads or later stores, write-back or uncached);
//             mfence for dma_mb (a store may pass a later load).
//   RISC-V    fence w,ow; fence ir,iorw; fence iorw,iorw (the I/O bits order register
//             accesses as well as memory).
//   32-bit Arm  dmb sy (on M-profile every DMB is full; nothing here targets A32 DMA).
//   other     a sequentially consistent fence: correct for the CPUs, unproven for a
//             device (a phase 15 item for any such target).
//
// A non-coherent DMA domain's map and unmap do cache maintenance ending in a DSB
// (hal/aarch64/src/cache.cpp), which orders more than these; a driver still issues them,
// since the same code runs over coherent domains.
//
// Tests: with VTR_BARRIER_TRACE defined (a test target's compile definition, never a
// product's) each call also counts itself in `trace`, and a register model's
// doorbell_check says whether a store-ordering barrier came before each doorbell. The
// instruction is still emitted. The read side (dma_rmb) has no such check: a model
// cannot see the CPU's loads; barrier_asm_check covers it.
#pragma once

#if defined(VTR_BARRIER_TRACE)
#include <cstdint>
#endif
#if !defined(__aarch64__) && !defined(__x86_64__) && !defined(__riscv) && !defined(__arm__)
#include <atomic>
#endif

namespace vtr::barrier {

#if defined(VTR_BARRIER_TRACE)
struct trace_counts {
  std::uint64_t wmb = 0, rmb = 0, mb = 0;
};
inline trace_counts trace{};

// For a register model's doorbell (a tail, a kick, a channel enable): ordered() is true
// when a barrier that orders stores (dma_wmb or dma_mb) ran since the previous call (or
// since construction), so the driver's ring stores were ordered before this doorbell.
struct doorbell_check {
  std::uint64_t seen = trace.wmb + trace.mb;
  bool ordered() noexcept {
    const std::uint64_t now = trace.wmb + trace.mb;
    const bool ok = now != seen;
    seen = now;
    return ok;
  }
};
#endif

inline void dma_wmb() noexcept {
#if defined(VTR_BARRIER_TRACE)
  ++trace.wmb;
#endif
#if defined(__aarch64__)
  asm volatile("dmb oshst" ::: "memory");
#elif defined(__x86_64__)
  asm volatile("" ::: "memory");
#elif defined(__riscv)
  asm volatile("fence w, ow" ::: "memory");
#elif defined(__arm__)
  asm volatile("dmb sy" ::: "memory");
#else
  std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}

inline void dma_rmb() noexcept {
#if defined(VTR_BARRIER_TRACE)
  ++trace.rmb;
#endif
#if defined(__aarch64__)
  asm volatile("dmb oshld" ::: "memory");
#elif defined(__x86_64__)
  asm volatile("" ::: "memory");
#elif defined(__riscv)
  asm volatile("fence ir, iorw" ::: "memory");
#elif defined(__arm__)
  asm volatile("dmb sy" ::: "memory");
#else
  std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}

inline void dma_mb() noexcept {
#if defined(VTR_BARRIER_TRACE)
  ++trace.mb;
#endif
#if defined(__aarch64__)
  asm volatile("dmb osh" ::: "memory");
#elif defined(__x86_64__)
  asm volatile("mfence" ::: "memory");
#elif defined(__riscv)
  asm volatile("fence iorw, iorw" ::: "memory");
#elif defined(__arm__)
  asm volatile("dmb sy" ::: "memory");
#else
  std::atomic_thread_fence(std::memory_order_seq_cst);
#endif
}

// The first two as a type, for portable code that a board tells its barriers
// (machine::device_order): around the word that starts a device and the one that says it is done.
struct dma_order {
  static void before_device() noexcept { dma_wmb(); }
  static void after_device() noexcept { dma_rmb(); }
};

} // namespace vtr::barrier
