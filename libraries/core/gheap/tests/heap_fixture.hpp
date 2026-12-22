// What the heap's tests share: the recording provider (recording_provider.hpp) under a store
// and a heap, and every policy a build can select.
#pragma once

#include "recording_provider.hpp"

#include <vtr/gheap/heap.hpp>
#include <vtr/testing/testing.hpp>

namespace gheap_test {

// A provider, a store over it and one heap.
template <class Policy>
struct one_heap {
  using store_type = gheap::segment_store<recording_provider, Policy>;
  using heap_type = gheap::heap<store_type>;
  recording_provider provider;
  store_type store;
  heap_type heap{store};
  explicit one_heap(gheap::store_options options = {})
      : store(provider, test_seed<Policy>(), options) {}
};

// Calls run.operator()<Policy>() for each sync, hardening and shape.
template <class F>
void every_policy(F run) {
  using namespace gheap;
  run.template operator()<heap_policy<alloc::local, no_hardening, huge_page_shape>>();
  run.template operator()<heap_policy<alloc::local, hardened, small_shape>>();
  run.template operator()<heap_policy<alloc::concurrent, no_hardening, small_shape>>();
  run.template operator()<heap_policy<alloc::concurrent, hardened, huge_page_shape>>();
}

} // namespace gheap_test
