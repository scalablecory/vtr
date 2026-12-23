// A hostile time synchronization service. The first byte picks what the rest is:
//   'm'  a byte for the version agreed so far, 2 for the reference time now (ms), then one
//        message;
//   'd'  a whole reading on the simulated host (testing/time_sync_model.hpp): a byte for the
//        kinds of versions it names, then 3 bytes for each of its messages, the first of which
//        says where to change it (or, 255, to cut it there), and the others to what;
//   'x'  the rest is hexadecimal text (blanks and line ends ignored) for one of the above, as
//        the seeds are.
// Whatever the host does: an answer is as long as its message and says that it is one; a
// reading is of a time since 1970 and of a moment that has been; a whole reading ends by its
// deadline, and every page comes back.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/hyperv/testing/time_sync_model.hpp>
#include <vtr/hyperv/time_sync.hpp>
#include <vtr/hyperv/vmbus.hpp>

namespace hv = vtr::hyperv;
namespace model = vtr::hyperv::testing;

namespace {

void check(bool holds) {
  if (!holds)
    std::abort();
}

// The input, read from the front; zeros past its end.
struct cursor {
  const std::uint8_t* at;
  std::size_t left;
  std::uint8_t byte() {
    if (left == 0)
      return 0;
    --left;
    return *at++;
  }
};

void check_time(const hv::host_time& reading, vtr::time::instant now) {
  check(reading.unix_ns >= 0 && reading.at.ns >= 0 && reading.at <= now);
  check(reading.unix_ns_at(now) >= reading.unix_ns);
}

void one_message(cursor in) {
  constexpr std::array versions = {hv::time_sync_version::none, hv::time_sync_version::v3,
                                   hv::time_sync_version::v4};
  const auto before = versions[in.byte() % versions.size()];
  const std::int64_t ms = in.byte() | std::int64_t{in.byte()} << 8;
  const vtr::time::instant now{ms * 1'000'000};
  const std::unique_ptr<std::byte[]> exact(new std::byte[in.left]);
  if (in.left != 0)
    std::memcpy(exact.get(), in.at, in.left);
  auto version = before;
  hv::host_time reading;
  const auto heard = hv::answer_time_sync({exact.get(), in.left}, now, version, reading);
  using what = hv::time_sync_heard;
  if (heard == what::malformed) {
    check(version == before);
    check(in.left == 0 || std::memcmp(exact.get(), in.at, in.left) == 0); // nothing written
    return;
  }
  check(in.left >= 28 && exact[25] == std::byte{5} && vtr::load_le32(&exact[20]) == 0);
  check(std::memcmp(exact.get(), in.at, 18) == 0); // the headers, but for the body's length
  check((heard == what::refused) == (version == hv::time_sync_version::none));
  check(heard == what::versions || heard == what::refused || version == before);
  if (heard == what::time)
    check_time(reading, now);
}

struct guest {
  model::hypervisor hyper;
  model::virtual_loop loop;
  model::vmbus_host host{hyper, loop};
  model::guest_memory memory{host};
  std::unique_ptr<std::array<hv::page, 2>> pages = std::make_unique<std::array<hv::page, 2>>();
  hv::basic_synic<model::access> synic{hv::features{~std::uint64_t{0}, true}, (*pages)[0],
                                       (*pages)[1], model::access{&hyper}};
  vtr::exec::executor ex{vtr::time::clock_ref(loop)};
  std::array<hv::offer_slot, 4> offers;
  std::array<hv::gpadl_slot, 4> gpadls;
  hv::vmbus bus{ex, host, synic, offers, gpadls};
  hv::vmbus_interrupts interrupts{synic};
  model::time_service service{host, loop};

  guest() {
    synic.enable_source(hv::vmbus_source, 0x40);
    host.add(service.device);
  }
};

vtr::task<void> read_time(guest& on) {
  const bool connected = (co_await on.bus.connect({.vp = 3})).has_value();
  const auto offer = on.bus.find_offer(hv::time_sync_class);
  check(connected);
  check(offer.has_value());
  const vtr::time::instant deadline = on.loop.now() + vtr::time::seconds(12);
  try {
    const auto reading = co_await hv::read_host_time(on.ex, on.bus, on.interrupts, *offer,
                                                     on.memory.take(4), 3, deadline);
    check(reading.has_value());
    check_time(*reading, on.loop.now());
  } catch (const vtr::io_failure&) { // the deadline, or no version in common
  }
  check(on.loop.now() <= deadline + vtr::time::milliseconds(1));
}
vtr::task<void> rest(guest& on) { (void)co_await on.ex.sleep_for(vtr::time::seconds(1)); }

void whole_reading(cursor in) {
  guest on;
  const unsigned kinds = in.byte();
  on.service.kinds.clear();
  for (std::uint16_t major = 1; major <= 5; ++major)
    if ((kinds >> major & 1) != 0)
      on.service.kinds.push_back(major);
  on.service.edit = [&](std::vector<std::byte>& bytes) {
    if (in.left == 0)
      return;
    const std::size_t at = in.byte(), to = in.byte(), more = in.byte();
    if (at == 255)
      bytes.resize(std::min(bytes.size(), to));
    else
      bytes[at % bytes.size()] = static_cast<std::byte>(to ^ more);
  };
  vtr::exec::run(on.ex, read_time(on), on.loop, on.bus, on.interrupts);
  vtr::exec::run(on.ex, rest(on), on.loop, on.bus, on.interrupts);
  check(on.memory.out == 0 && on.host.gpadls() == 0);
}

void run(cursor in) {
  switch (in.byte()) {
  case 'm':
    return one_message(in);
  case 'd':
    return whole_reading(in);
  default:
    return;
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0 || data[0] != 'x') {
    run({data, size});
    return 0;
  }
  std::vector<std::uint8_t> decoded;
  int high = -1;
  for (std::size_t i = 1; i < size; ++i) {
    const char c = static_cast<char>(data[i]);
    const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    if (digit < 0)
      continue;
    if (high < 0) {
      high = digit;
    } else {
      decoded.push_back(static_cast<std::uint8_t>(high << 4 | digit));
      high = -1;
    }
  }
  run({decoded.data(), decoded.size()});
  return 0;
}
