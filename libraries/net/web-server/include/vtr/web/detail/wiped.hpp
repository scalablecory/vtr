// A value with a secret in it, which is wiped when it goes.
#pragma once

#include <vtr/crypto/bytes.hpp>

namespace vtr::web::detail {

template <class T>
struct wiped {
  T value{};
  wiped() = default;
  wiped(const wiped&) = delete;
  wiped& operator=(const wiped&) = delete;
  ~wiped() { crypto::wipe_object(value); }
};

} // namespace vtr::web::detail
