// Selected source compilation and externally visible layout witnesses on both pointer
// widths. Array symbol byte counts are the represented type sizes, read with nm -S.
#include <vtr/pools/notifying_buffer_pool.hpp>

namespace {
struct publication {
  unsigned* count;
  void operator()() const noexcept { ++*count; }
};
} // namespace

extern "C" {
char notifying_layout_plain_buffer[sizeof(vtr::buffer_pool)];
char notifying_layout_plain_paged[sizeof(vtr::paged_buffer_pool<>)];
char notifying_layout_selected_buffer[sizeof(vtr::notifying_buffer_pool<publication>)];
char notifying_layout_selected_paged[sizeof(vtr::notifying_paged_buffer_pool<publication>)];
char notifying_layout_lease[sizeof(vtr::lease)];

int vtr_notifying_pool_probe() {
  unsigned count = 0;
  vtr::notifying_fixed_buffer_pool<64, 1, publication> fixed(publication{&count});
  auto first = fixed.try_acquire();
  first.reset();
  vtr::notifying_paged_buffer_pool<publication> paged(128, publication{&count});
  auto second = paged.try_acquire();
  second.reset();
  return static_cast<int>(count);
}
}
