// The real machine: an image's (machine.hpp).
#include <cstdint>
#include <optional>
#include <vtr/core/failure.hpp>
#include <vtr/hyperv/detail/heap_pages.hpp>
#include <vtr/hyperv/machine.hpp>
#include <vtr/x86_64/x86_64.hpp>

namespace vtr::hyperv {

namespace {
// The reading of the host's clock outlives the machine: it counts on the partition's time, which
// goes on, and the host says nothing for 5 s after it.
constinit std::optional<host_time> told_this_boot;
} // namespace

detail::system_pages::system_pages()
    : first_(static_cast<page*>(alloc::pages::allocate(count * sizeof(page)))) {
  if (first_ == nullptr)
    raise<out_of_space>(guest_error::no_memory);
}
detail::system_pages::~system_pages() { alloc::pages::deallocate(first_, count * sizeof(page)); }

machine::machine(unsigned line)
    : guest(loop_, bus_, channels_, told_this_boot),
      bus_(loop_, calls_, interrupts_, {}, {}, detail::record_pages()),
      found_(x86_64::interrupt_sink()) {
  set_vp(vp_index(offered_));
  x86_64::set_interrupt_sink(&arrivals_);
  interrupts_.enable_source(vmbus_source,
                            static_cast<std::uint8_t>(x86_64::msi_vector_base + line));
}
machine::~machine() { x86_64::set_interrupt_sink(found_); }

lease machine::take_pages(std::size_t count) noexcept { return detail::heap_pages(count); }

} // namespace vtr::hyperv
