// An object that all cores use, one at a time: sync::guarded. An image runs on one core, and there
// it is the object alone.
#pragma once

#include <utility>
#if __STDC_HOSTED__
#include <vtr/sync/guarded.hpp>
#endif

namespace shop {

#if __STDC_HOSTED__
template <class T>
using for_all_cores = vtr::sync::guarded<T>;
#else
template <class T>
class for_all_cores {
public:
  explicit for_all_cores(auto&&... args) : value_(std::forward<decltype(args)>(args)...) {}
  auto with(auto&& use) { return use(value_); }

private:
  T value_;
};
#endif

} // namespace shop
