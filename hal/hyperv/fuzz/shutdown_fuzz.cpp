// A hostile shutdown service. The first byte picks what the rest is:
//   'm'  a byte for whether a version was agreed so far, then one message;
//   'd'  a whole wait on the simulated host (testing/shutdown_model.hpp): a byte for the versions
//        that the service names, one for the flags of its wish, then 3 bytes for each of its
//        messages, the first of which says where to change it (or, 255, to cut it there), and the
//        others to what;
//   'x'  see seed_text.hpp.
// Whatever the host does: an answer is as long as its message and says that it is one, a wish is
// heard only after a version was agreed, a hibernation is never one, the wait ends when it is
// asked to, and every page comes back.
#include "seed_text.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/hyperv/shutdown.hpp>
#include <vtr/hyperv/testing/machine.hpp>
#include <vtr/hyperv/testing/shutdown_model.hpp>

namespace hv = vtr::hyperv;
namespace model = vtr::hyperv::testing;

namespace {

void check(bool holds) {
  if (!holds)
    std::abort();
}

// The first byte of `in`, which goes; 0 past its end.
std::uint8_t take(std::span<const std::uint8_t>& in) {
  if (in.empty())
    return 0;
  const std::uint8_t first = in[0];
  in = in.subspan(1);
  return first;
}

void one_message(std::span<const std::uint8_t> in) {
  const bool before = (take(in) & 1) != 0;
  const std::unique_ptr<std::byte[]> exact(new std::byte[in.size()]);
  std::ranges::copy(std::as_bytes(in), exact.get());
  bool agreed = before;
  hv::power_wish wish{};
  using what = hv::shutdown_heard;
  const what heard = hv::answer_shutdown({exact.get(), in.size()}, agreed, wish);
  if (heard == what::malformed) {
    check(agreed == before);
    check(in.empty() || std::memcmp(exact.get(), in.data(), in.size()) == 0); // nothing written
    return;
  }
  check(in.size() >= 28 && exact[25] == std::byte{5});
  check(std::memcmp(exact.get(), in.data(), 18) == 0); // the headers, but for the body's length
  check((vtr::load_le32(&exact[20]) == 0) == (heard != what::declined));
  if (heard == what::versions || heard == what::refused)
    check(agreed == (heard == what::versions));
  else
    check(agreed == before);
  if (heard == what::wish)
    check(before && in.size() >= 40 && (vtr::load_le32(&exact[36]) & ~std::uint32_t{3}) == 0);
}

vtr::task<std::optional<hv::power_wish>> wait(hv::guest& vm) {
  vtr::io::cancel_source stop;
  const vtr::exec::executor::deadline end(vm.loop(), stop,
                                          vm.loop().now() + vtr::time::seconds(20));
  co_return co_await hv::shutdown_requested(vm, stop.token());
}

void whole_wait(std::span<const std::uint8_t> in) {
  model::hypervisor hypervisor;
  model::virtual_loop clock;
  model::vmbus_host host(hypervisor, clock);
  model::shutdown_service service(host);
  host.add(service.device);
  const unsigned kinds = take(in);
  const std::uint32_t flags = take(in);
  service.kinds.clear();
  for (std::uint16_t minor = 0; minor < 8; ++minor)
    if ((kinds >> minor & 1) != 0)
      service.kinds.push_back({3, minor});
  service.edit = [&](std::vector<std::byte>& bytes) {
    if (in.empty())
      return;
    const std::size_t at = take(in), to = take(in), more = take(in);
    if (at == 255)
      bytes.resize(std::min(bytes.size(), to));
    else
      bytes[at % bytes.size()] = static_cast<std::byte>(to ^ more);
  };
  clock.after(vtr::time::seconds(5), [&] { service.ask(flags); });

  model::machine vm(host);
  const vtr::time::instant start = clock.now();
  const auto wish = vm.run(wait(vm));
  check(clock.now() <= start + vtr::time::seconds(22));
  check(!wish || (!service.status.empty() && service.status.back() == 0));
  check(vm.pages_out() == 0 && host.gpadls() == 0);
}

void run(std::span<const std::uint8_t> in) {
  switch (take(in)) {
  case 'm':
    return one_message(in);
  case 'd':
    return whole_wait(in);
  default:
    return;
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  seed::decode({data, size}, run);
  return 0;
}
