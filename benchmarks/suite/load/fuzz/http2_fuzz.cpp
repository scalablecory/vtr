// Fuzzes what a server says by HTTP/2 to a connection with four requests on their way: it is
// judged the same when it comes in one piece and when it comes in three, each request ends once at
// most, no more is used up than there is, and nothing stands still while bytes are left.
//
// Input: bytes 0 and 1 pick the two cuts. Then come frames, each of a type, flags, a stream and a
// length, one byte each, and so many bytes of payload; the last may be cut off. The right answer is
// a 200 with "hello".
#include "../http2.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/http2/frame.hpp>

namespace {

constexpr std::size_t requests = 4;

// What a worker keeps for a connection, and what was said of its requests.
struct asked {
  std::vector<load::http2::mark> sent;
  std::vector<std::pair<std::uint32_t, int>> ends; // the stream, and its status or under 0
  bool over = false;

  std::size_t count() const noexcept { return sent.size(); }
  load::http2::mark& mark_of(std::size_t i) noexcept { return sent[i]; }
  void ended(std::size_t i, load::verdict what, std::uint16_t status) {
    end(i, status * 10 + static_cast<int>(what));
  }
  void cut_off(std::size_t i, std::string_view) { end(i, -1); }
  void malformed(std::size_t i) { end(i, -2); }
  void refused(std::size_t i) { end(i, -3); }
  void end(std::size_t i, int how) {
    if (i >= sent.size())
      __builtin_trap();
    ends.emplace_back(sent[i].stream, how);
    sent.erase(sent.begin() + static_cast<std::ptrdiff_t>(i));
  }
};

asked hear(std::span<const std::byte> all, std::size_t first, std::size_t second) {
  const load::target page{.host = "a", .authority = "a", .path = "/", .headers = {}};
  const load::right_answer right{.status = 200, .content = "hello"};
  load::http2::common common(page, right, requests, nullptr);
  load::http2 wire(common);
  asked out;
  out.sent.resize(requests);
  wire.begin();
  const auto mark_of = [&](std::size_t i) -> load::http2::mark& { return out.sent[i]; };
  if (wire.fill(requests, mark_of).requests != requests)
    __builtin_trap();

  std::vector<std::byte> left;
  for (const auto piece :
       {all.first(first), all.subspan(first, second - first), all.subspan(second)}) {
    left.insert(left.end(), piece.begin(), piece.end());
    while (!wire.over()) {
      // Of exactly this size, so that a read past its end is seen.
      const auto bytes = std::make_unique<std::byte[]>(left.size());
      std::copy(left.begin(), left.end(), bytes.get());
      const std::size_t used = wire.feed({bytes.get(), left.size()}, false, out);
      if (used > left.size())
        __builtin_trap();
      left.erase(left.begin(), left.begin() + static_cast<std::ptrdiff_t>(used));
      const bool held = wire.holds();
      const std::size_t wrote = wire.fill(0, mark_of).bytes.size();
      if (held && used == 0 && wrote == 0)
        __builtin_trap(); // neither side would ever go on
      if (!held)
        break;
    }
  }
  out.over = wire.over();
  return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 6 || size > 8000)
    return 0;
  std::vector<std::byte> all;
  for (std::size_t at = 2; at + 4 <= size;) {
    const std::size_t length = data[at + 3];
    std::byte head[vtr::http2::frame_header_size];
    vtr::http2::write_frame_header(head, {static_cast<std::uint32_t>(length),
                                          static_cast<vtr::http2::frame_type>(data[at]),
                                          data[at + 1], data[at + 2]});
    all.insert(all.end(), std::begin(head), std::end(head));
    at += 4;
    for (std::size_t i = 0; i < length && at < size; ++i, ++at)
      all.push_back(static_cast<std::byte>(data[at]));
  }
  const std::size_t one = data[0] * all.size() / 255;
  const std::size_t other = data[1] * all.size() / 255;
  const asked whole = hear(all, all.size(), all.size());
  const asked cut = hear(all, std::min(one, other), std::max(one, other));
  if (whole.ends != cut.ends || whole.over != cut.over)
    __builtin_trap();
  return 0;
}
