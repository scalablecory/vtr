// The bodies of a no-OS image's <stdexcept> (freestanding/stdexcept): the text that an
// exception keeps or copies, and the classes' members, whose vtables and type-infos they
// bring. An archive member of its own: only a program that names one of the classes links it.
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <vtr/cxxabi/runtime.hpp>

// Around the image's .rodata, from its linker script. Hidden, as in except_table.cpp.
extern "C" {
[[gnu::visibility("hidden")]] extern const char __rodata_start[]; // NOLINT
[[gnu::visibility("hidden")]] extern const char __rodata_end[];   // NOLINT
}

namespace vtr::cxxabi {

error_text::error_text(const char* text) noexcept : text_(text) {
  const auto at = reinterpret_cast<std::uintptr_t>(text);
  if (at >= reinterpret_cast<std::uintptr_t>(__rodata_start) &&
      at < reinterpret_cast<std::uintptr_t>(__rodata_end))
    return;
  const std::size_t length = std::strlen(text) + 1;
  const std::size_t bytes = sizeof(copied) + length;
  void* const memory = vtr_exception_take(bytes);
  if (memory == nullptr) {
    text_ = "(no memory was left for this error's text)";
    return;
  }
  copy_ = new (memory) copied{.users = 1, .bytes = bytes};
  text_ = static_cast<const char*>(std::memcpy(copy_ + 1, text, length));
}

error_text::error_text(const error_text& other) noexcept : text_(other.text_), copy_(other.copy_) {
  if (copy_ != nullptr)
    copy_->users.fetch_add(1, std::memory_order_relaxed);
}

error_text& error_text::operator=(const error_text& other) noexcept {
  // The other's first: it may be this one.
  if (other.copy_ != nullptr)
    other.copy_->users.fetch_add(1, std::memory_order_relaxed);
  release();
  text_ = other.text_;
  copy_ = other.copy_;
  return *this;
}

error_text::~error_text() { release(); }

void error_text::release() noexcept {
  if (copy_ != nullptr && copy_->users.fetch_sub(1, std::memory_order_acq_rel) == 1)
    vtr_exception_give(copy_, copy_->bytes);
}

} // namespace vtr::cxxabi

namespace std {

logic_error::logic_error(const char* text) noexcept : text_(text) {}
logic_error::logic_error(const logic_error&) noexcept = default;
logic_error& logic_error::operator=(const logic_error&) noexcept = default;
logic_error::~logic_error() noexcept = default;
const char* logic_error::what() const noexcept { return text_.get(); }

runtime_error::runtime_error(const char* text) noexcept : text_(text) {}
runtime_error::runtime_error(const runtime_error&) noexcept = default;
runtime_error& runtime_error::operator=(const runtime_error&) noexcept = default;
runtime_error::~runtime_error() noexcept = default;
const char* runtime_error::what() const noexcept { return text_.get(); }

domain_error::~domain_error() noexcept = default;
invalid_argument::~invalid_argument() noexcept = default;
length_error::~length_error() noexcept = default;
out_of_range::~out_of_range() noexcept = default;
range_error::~range_error() noexcept = default;
overflow_error::~overflow_error() noexcept = default;
underflow_error::~underflow_error() noexcept = default;

} // namespace std
