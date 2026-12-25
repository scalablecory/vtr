// The barriers as a register model sees them (VTR_BARRIER_TRACE): each call counts once,
// and doorbell_check says whether a store-ordering barrier ran since the last doorbell.
// The instructions themselves are checked by barrier_asm_check.
#include <vtr/barrier/dma.hpp>
#include <vtr/testing/testing.hpp>

namespace b = vtr::barrier;

TEST_CASE("barrier: each barrier counts once in the trace") {
  const b::trace_counts before = b::trace;
  b::dma_wmb();
  CHECK_EQ(b::trace.wmb, before.wmb + 1);
  CHECK_EQ(b::trace.rmb, before.rmb);
  CHECK_EQ(b::trace.mb, before.mb);
  b::dma_rmb();
  CHECK_EQ(b::trace.rmb, before.rmb + 1);
  b::dma_mb();
  CHECK_EQ(b::trace.mb, before.mb + 1);
  CHECK_EQ(b::trace.wmb, before.wmb + 1);
}

TEST_CASE("barrier: a doorbell is ordered by a dma_wmb or dma_mb since the last one") {
  b::doorbell_check d;
  CHECK(!d.ordered()); // nothing since construction
  b::dma_wmb();
  CHECK(d.ordered());
  CHECK(!d.ordered()); // the same barrier does not order a second doorbell
  b::dma_mb();
  CHECK(d.ordered());
  b::dma_wmb();
  b::dma_wmb();
  CHECK(d.ordered());
  CHECK(!d.ordered());
}

TEST_CASE("barrier: dma_order puts a store barrier before the device, a load barrier after") {
  const b::trace_counts before = b::trace;
  b::dma_order::before_device();
  CHECK_EQ(b::trace.wmb, before.wmb + 1);
  CHECK_EQ(b::trace.rmb, before.rmb);
  b::dma_order::after_device();
  CHECK_EQ(b::trace.wmb, before.wmb + 1);
  CHECK_EQ(b::trace.rmb, before.rmb + 1);
  CHECK_EQ(b::trace.mb, before.mb);
}

TEST_CASE("barrier: dma_rmb does not order a doorbell") {
  b::doorbell_check d;
  b::dma_rmb();
  CHECK(!d.ordered());
}

TEST_CASE("barrier: two models check independently") {
  b::doorbell_check a;
  b::dma_wmb();
  b::doorbell_check c; // made after the barrier: it has not seen one
  CHECK(a.ordered());
  CHECK(!c.ordered());
}
