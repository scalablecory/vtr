// What a program gave guest::run (guest.hpp), kept without its type until run() returns it.
#pragma once

#include <optional>
#include <utility>
#include <vtr/coro/task.hpp>

namespace vtr::hyperv::detail {

// What the program returned.
template <class T>
struct program_result {
  std::optional<T> value;
  T take() { return std::move(*value); }
};
template <>
struct program_result<void> {
  void take() const noexcept {}
};

template <class T>
task<void> keep_result(task<T> program, program_result<T>& out_result) {
  out_result.value.emplace(co_await std::move(program));
}
inline task<void> keep_result(task<void> program, program_result<void>&) { return program; }

} // namespace vtr::hyperv::detail
