// An order over a connection. What is written at once need not arrive at once.
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/stream.hpp>
#include <vtr/sim/world.hpp>

using namespace vtr;

namespace {

// guide: hasty
// Takes what the first read gives for the whole order.
template <io::byte_stream Stream>
task<void> hasty_shop(Stream& line, auto& papers, std::string& order) {
  lease paper = papers.try_acquire();
  if (!paper)
    co_return;
  const auto heard = co_await line.read(std::move(paper));
  const auto text = heard.buffer.bytes();
  order.assign(reinterpret_cast<const char*>(text.data()), text.size());
}
// guide: end

// guide: patient
// Reads on until the line is complete. Without its end, the order is none.
template <io::byte_stream Stream>
task<void> patient_shop(Stream& line, auto& papers, std::string& order) {
  while (!order.ends_with('\n') && order.size() < 100) {
    lease paper = papers.try_acquire();
    if (!paper)
      break; // no memory
    const auto heard = co_await line.read(std::move(paper));
    if (!heard.status || *heard.status == 0)
      break; // the customer has hung up
    const auto text = heard.buffer.bytes();
    order.append(reinterpret_cast<const char*>(text.data()), text.size());
  }
}
// guide: end

task<void> say(sim::stream& line, paged_buffer_pool<>& papers, std::string_view text) {
  lease paper = papers.try_acquire();
  if (!paper)
    co_return;
  std::memcpy(paper.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await io::write_all(line, std::move(paper)); // write() may take only a part
}

task<void> both(task<void> first, task<void> second) {
  co_await when_all(std::move(first), std::move(second));
}

// guide: call
void call(const char* name, auto shop) {
  sim::world world;
  sim::virtual_clock clock(world);
  sim::io_backend devices(world);
  auto [here, there] = sim::make_stream_pair(devices, {.max_chunk = 4, .partial_write = 0.5});
  // guide: end

  paged_buffer_pool<> papers(100);
  exec::executor ex{time::clock_ref(clock)};
  std::string order;
  exec::run(ex, both(shop(there, papers, order), say(here, papers, "one pizza\n")), world);
  std::printf("%s heard \"%s\"\n", name, order.substr(0, order.find('\n')).c_str());
}

} // namespace

int main() {
  // guide: main
  call("the hasty shop", hasty_shop<sim::stream, paged_buffer_pool<>>);
  call("the patient shop", patient_shop<sim::stream, paged_buffer_pool<>>);
  // guide: end
}
