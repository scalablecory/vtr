// Runs a byte string as a sequence of timer_heap operations and checks each against a
// reference model (a flag per node and a scan for the minimum). Shared by time_test's
// random sequences and the timer_heap_fuzz target.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/time/timer_heap.hpp>

namespace vtr::time::testing {

// False at the first disagreement between the heap and the model.
inline bool run_heap_ops(std::span<const std::uint8_t> ops) {
  constexpr std::size_t nodes_count = 64;
  timer_heap h;
  std::array<timer_node, nodes_count> nodes{};
  std::array<bool, nodes_count> in{};
  std::size_t count = 0;
  const auto model_min = [&] {
    instant m = instant::max();
    for (std::size_t i = 0; i < nodes_count; ++i)
      if (in[i] && nodes[i].when < m)
        m = nodes[i].when;
    return m;
  };
  const auto index_of = [&](const timer_node* n) {
    return static_cast<std::size_t>(n - nodes.data());
  };
  std::size_t i = 0;
  const auto arg = [&]() -> std::uint8_t { return i < ops.size() ? ops[i++] : 0; };
  while (i < ops.size()) {
    const std::uint8_t b = ops[i++];
    const std::size_t idx = (b >> 2) % nodes_count;
    switch (b & 3) {
    case 0:
    case 1: // arm or disarm one node; deadlines from one byte, so ties are common
      if (in[idx]) {
        h.erase(nodes[idx]);
        in[idx] = false;
        --count;
      } else {
        nodes[idx].when = instant{arg()};
        h.insert(nodes[idx]);
        in[idx] = true;
        ++count;
      }
      break;
    case 2: { // pop what is due
      const instant now{arg()};
      const instant m = model_min();
      timer_node* p = h.pop_expired(now);
      if (m > now) {
        if (p)
          return false;
        break;
      }
      if (!p || p->when != m || !in[index_of(p)] || p->armed())
        return false;
      in[index_of(p)] = false;
      --count;
      break;
    }
    default: // pop everything due at the largest deadline seen so far, in order
      if (b & 0x80) {
        instant last = instant::min();
        while (timer_node* p = h.pop_expired(instant{255})) {
          if (p->when < last || !in[index_of(p)])
            return false;
          last = p->when;
          in[index_of(p)] = false;
          --count;
        }
      }
      break;
    }
    if (h.size() != count || h.empty() != (count == 0) || h.next() != model_min())
      return false;
    for (std::size_t k = 0; k < nodes_count; ++k)
      if (nodes[k].armed() != in[k])
        return false;
  }
  // Drain: every node left comes out, earliest first.
  instant last = instant::min();
  while (timer_node* p = h.pop_expired(instant::max())) {
    if (p->when < last || !in[index_of(p)])
      return false;
    last = p->when;
    in[index_of(p)] = false;
    --count;
  }
  return count == 0 && h.empty();
}

} // namespace vtr::time::testing
