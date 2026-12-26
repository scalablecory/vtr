// The UEFI host's console queue (log::queued_sink's slots, uefi/.../host_log.hpp): the
// records the serial console may fall behind the other sinks by before it drops lines and
// says how many. Its size is the event-log option's `console_records`
// (event_log_option.hpp), which the option's valid() bounds; the records come from the page
// heap with the event-log part and go back with it. Common, so that it is tested hosted
// (examples/hello-web/tests/console_queue_test.cpp).
#pragma once

#include <cstddef>
#include <new>
#include <span>
#include <vtr/allocators/pages.hpp>
#include <vtr/log/record.hpp>

namespace vtr::web_host {

// `count` records from the page heap, taken at construction and given back at destruction;
// none (slots() empty: the console then prints only the notices of what it dropped) when
// the heap has no room or `count` is 0. `count` times the record's size must not overflow
// (web::event_log_at::valid() checks it).
class console_queue {
public:
  explicit console_queue(std::size_t count) noexcept
      : count_(count),
        slots_(count == 0 ? nullptr
                          : static_cast<log::record*>(alloc::pages::allocate(
                                count * sizeof(log::record), alignof(log::record)))) {
    if (slots_ != nullptr)
      for (std::size_t i = 0; i < count_; ++i)
        ::new (static_cast<void*>(slots_ + i)) log::record;
  }
  // `option`'s console_records (a web::event_log_at), or none when it is not valid().
  template <class Option>
    requires requires(const Option& option) { option.console_records; }
  explicit console_queue(const Option& option) noexcept
      : console_queue(option.valid() ? std::size_t{option.console_records} : 0) {}
  console_queue(const console_queue&) = delete;
  console_queue& operator=(const console_queue&) = delete;
  // The records are trivially destructible: only their pages go back.
  ~console_queue() {
    if (slots_ != nullptr)
      alloc::pages::deallocate(slots_, count_ * sizeof(log::record), alignof(log::record));
  }
  [[nodiscard]] std::span<log::record> slots() const noexcept {
    return slots_ != nullptr ? std::span<log::record>(slots_, count_) : std::span<log::record>();
  }

private:
  std::size_t count_;  // the records asked for; set at construction
  log::record* slots_; // their pages; null: none
};

} // namespace vtr::web_host
