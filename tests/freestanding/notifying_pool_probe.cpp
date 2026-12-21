// Selected source compilation and externally visible layout witnesses on both pointer
// widths. Array symbol byte counts are the represented type sizes, read with nm -S.
#include <vtr/io/source_bound_stream.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>

namespace {
struct publication {
  unsigned* count;
  void operator()() const noexcept { ++*count; }
};
struct layout_queue {
  struct node_type : vtr::queue_hook {
    std::coroutine_handle<> handle;
  };
  void post(node_type& node) noexcept { ready.push(node); }
  void unpost(node_type& node) noexcept { (void)ready.remove(node); }
  vtr::intrusive_queue<node_type> ready;
};
using signal_type = vtr::io::buffer_release_signal<layout_queue>;
using source_type =
    vtr::io::waitable_buffer_source<vtr::notifying_buffer_pool<publication>, layout_queue>;
using stream_type =
    vtr::io::source_bound_stream<vtr::io::testing::scripted_stream<false, 128>, source_type>;
} // namespace

extern "C" {
char notifying_layout_plain_buffer[sizeof(vtr::buffer_pool)];
char notifying_layout_plain_paged[sizeof(vtr::paged_buffer_pool<>)];
char notifying_layout_selected_buffer[sizeof(vtr::notifying_buffer_pool<publication>)];
char notifying_layout_selected_paged[sizeof(vtr::notifying_paged_buffer_pool<publication>)];
char notifying_layout_lease[sizeof(vtr::lease)];
char notifying_layout_signal[sizeof(signal_type)];
char notifying_layout_source[sizeof(source_type)];
char notifying_layout_acquire_waiter[sizeof(decltype(std::declval<signal_type&>().changed(0, {})))];
char notifying_layout_read_operation[sizeof(typename stream_type::read_awaiter)];
char notifying_layout_stream[sizeof(stream_type)];
char notifying_layout_plain_stream[sizeof(
    vtr::io::byte_stream_as_stream<vtr::io::testing::scripted_stream<false, 128>, source_type>)];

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

int vtr_notifying_observation_probe() {
  layout_queue queue;
  signal_type signal(queue);
  unsigned count = 0;
  vtr::notifying_fixed_buffer_pool<64, 1, publication> pool(publication{&count});
  vtr::io::waitable_buffer_source source(pool, signal);
  const auto epoch = source.release_epoch();
  auto wait = source.released(epoch);
  source.notify_recovery();
  const bool same = &source.provider() == &pool;
  return same && wait.await_ready() && wait.await_resume() ? 0 : 1;
}

int vtr_notifying_acquire_probe() {
  layout_queue queue;
  signal_type signal(queue);
  auto notify = [&signal]() noexcept { signal(); };
  vtr::notifying_fixed_buffer_pool<64, 1, decltype(notify)> pool(notify);
  vtr::io::waitable_buffer_source<decltype(pool), layout_queue> source(pool, signal);
  using native = vtr::io::testing::scripted_stream<false, 128>;
  vtr::io::source_bound_stream<native, decltype(source)> stream(native{}, source);
  stream.inner().feed("x");
  auto read = stream.read();
  stream.inner().poll();
  auto received = read.await_resume();
  return received ? static_cast<int>(received->size()) : 0;
}
}
