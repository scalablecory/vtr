// tls::received_records alone, over a transport whose pieces the test cuts: what it holds of them
// and of the default pool at each moment, and that no text is left in either.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <random>
#include <span>
#include <utility>
#include <vector>
#include <vtr/allocators/pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls_stream/received_records.hpp>

using namespace vtr;

namespace {

using bytes = std::vector<std::byte>;
constexpr std::size_t head = tls::record_header_size;
constexpr std::size_t tag = 17; // behind the text: the inner type and the tag

std::byte text_at(std::size_t where) noexcept {
  return static_cast<std::byte>((where * 31 + where / 251) % 255 + 1); // (never 0, as wiped)
}

// A record of `size` bytes of text, which begins `from` bytes into all text. "Sealed": each byte
// of it is another one on the wire.
constexpr std::byte sealed{0x5a};
void add_record(bytes& wire, std::size_t from, std::size_t size) {
  const std::size_t length = size + tag;
  for (const std::size_t one :
       {std::size_t{23}, std::size_t{3}, std::size_t{3}, length >> 8, length & 0xff})
    wire.push_back(static_cast<std::byte>(one));
  for (std::size_t i = 0; i < size; ++i)
    wire.push_back(text_at(from + i) ^ sealed);
  wire.insert(wire.end(), tag, std::byte{0xee});
}

// The transport: data() is the first piece that came.
struct pieces {
  struct one {
    bytes what;
    std::size_t from = 0;
  };
  std::deque<one*> come;
  std::size_t lent = 0;   // pieces that a lease has
  bool text_left = false; // in one that came back
  ~pieces() {
    for (one* p : come)
      delete p;
  }
  void arrives(std::span<const std::byte> what) {
    come.push_back(new one{bytes(what.begin(), what.end())});
  }
  std::span<const std::byte> data() const noexcept {
    return come.empty()
               ? std::span<const std::byte>{}
               : std::span<const std::byte>(come.front()->what).subspan(come.front()->from);
  }
  void consume(std::size_t n) noexcept {
    come.front()->from += n;
    if (data().empty()) {
      delete come.front();
      come.pop_front();
    }
  }
  struct loan {
    pieces* of;
    bytes what;
  };
  lease take(std::size_t n) {
    auto* const out = new loan{this, bytes(data().begin(), data().begin() + std::ptrdiff_t(n))};
    consume(n);
    ++lent;
    lease given(
        out->what.data(), static_cast<std::uint32_t>(n),
        [](void* ctx, std::byte*) noexcept {
          auto* const back = static_cast<loan*>(ctx);
          --back->of->lent;
          back->of->text_left |=
              !std::ranges::all_of(back->what, [](std::byte b) { return b == std::byte{0}; });
          delete back;
        },
        out);
    given.commit(static_cast<std::uint32_t>(n));
    return given;
  }
};

// What a connection does with a whole record: opens it in place.
void open(tls::received_records& in) {
  const std::span<std::byte> record = in.record();
  VTR_ASSERT(record.size() >= head + tag);
  const std::span<std::byte> text = record.subspan(head, record.size() - head - tag);
  for (std::byte& b : text)
    b ^= sealed;
  if (text.empty())
    in.dropped();
  else
    in.opened(text);
}

std::uint64_t blocks_out() {
  const auto now = alloc::default_pool::stats();
  return now.allocations + now.large - now.frees - now.large_frees;
}

bool is_text(std::span<const std::byte> what, std::size_t from) {
  for (std::size_t i = 0; i < what.size(); ++i)
    if (what[i] != text_at(from + i))
      return false;
  return true;
}

} // namespace

TEST_CASE("received records: one that lies whole in a piece is opened there") {
  const std::uint64_t before = blocks_out();
  pieces below;
  tls::received_records in;
  bytes wire;
  add_record(wire, 0, 1000);
  add_record(wire, 1000, 200);
  below.arrives(wire);
  REQUIRE(in.gather(below));
  CHECK_EQ(in.record().size(), head + 1000 + tag);
  const std::byte* const where = in.record().data();
  CHECK(in.gather(below)); // asked again, it is the same
  CHECK(in.record().data() == where);
  in.settle(); // the connection is not done with it
  CHECK(in.record().data() == where);
  open(in);
  CHECK(in.text().data() == where + head);
  CHECK_EQ(blocks_out(), before); // no copy
  CHECK_EQ(below.lent, 1u);
  CHECK(is_text(in.text(), 0));
  in.consume(1000);
  CHECK_EQ(below.lent, 0u); // at once, not with the next wait
  CHECK(in.empty());
  CHECK(!below.text_left);
}

TEST_CASE("received records: who waits holds no piece of the transport's") {
  pieces below;
  tls::received_records in;
  bytes wire;
  add_record(wire, 0, 900);
  below.arrives(wire);
  REQUIRE(in.gather(below));
  open(in);
  in.consume(400);
  CHECK_EQ(below.lent, 1u);
  in.settle();
  CHECK_EQ(below.lent, 0u);
  CHECK(!below.text_left);
  CHECK_EQ(in.text().size(), 500u);
  CHECK(is_text(in.text(), 400));
  CHECK(in.block_bytes() >= 500 && in.block_bytes() <= 1024);
}

TEST_CASE("received records: no text is left in a block that went back") {
  pieces below;
  bytes wire;
  add_record(wire, 0, 900);
  below.arrives(std::span(wire).first(500));
  tls::received_records in;
  REQUIRE(!in.gather(below));
  below.arrives(std::span(wire).subspan(500));
  REQUIRE(in.gather(below));
  open(in);
  const std::size_t size = in.block_bytes();
  const std::byte* const was = in.text().data();
  in.consume(900);
  // The pool gives the same block to who asks next.
  auto* const again = static_cast<std::byte*>(alloc::default_pool::allocate(size));
  REQUIRE(was > again && was + 900 <= again + size);
  CHECK(std::all_of(was, was + 900, [](std::byte b) { return b == std::byte{0}; }));
  alloc::default_pool::deallocate(again, size);
}

TEST_CASE("received records: memory grows with what has come, not with what a header says") {
  const std::uint64_t before = blocks_out();
  pieces below;
  bytes wire;
  add_record(wire, 0, tls::max_plaintext);
  const std::uint64_t asked_before = alloc::default_pool::stats().allocations;
  tls::received_records in;
  std::size_t most = 0;
  for (std::size_t came = 1; came < wire.size(); ++came) {
    below.arrives(std::span(wire).subspan(came - 1, 1));
    REQUIRE(!in.gather(below));
    in.settle();
    CHECK_EQ(in.record_needs(), came < head ? 0u : wire.size());
    REQUIRE(in.block_bytes() <= std::max<std::size_t>(64, 5 * came + 320));
    most = std::max(most, in.block_bytes());
    REQUIRE(below.come.empty() && below.lent == 0);
  }
  CHECK(most <= wire.size() + 128); // and never more than the record
  CHECK(alloc::default_pool::stats().allocations - asked_before <= 40); // in few steps
  below.arrives(std::span(wire).last(1));
  REQUIRE(in.gather(below));
  open(in);
  CHECK(is_text(in.text(), 0));
  in.consume(tls::max_plaintext);
  CHECK_EQ(blocks_out(), before);
}

TEST_CASE("received records: small ones lie packed") {
  pieces below;
  tls::received_records in;
  for (std::size_t i = 0; i < 4000; ++i) {
    bytes wire;
    add_record(wire, i, 1);
    below.arrives(wire);
    REQUIRE(in.gather(below));
    open(in);
    in.settle();
    REQUIRE(below.lent == 0);
  }
  CHECK_EQ(in.text().size(), 4000u);
  CHECK(is_text(in.text(), 0));
  CHECK(in.block_bytes() <= 4 * (4000 + 64) + 64);
}

TEST_CASE("received records: a header that is refused is shown at once, and nothing behind it") {
  for (const std::size_t cut : {std::size_t{2}, head, head + 9}) {
    pieces below;
    tls::received_records in;
    bytes wire;
    add_record(wire, 0, 100);
    wire[3] = std::byte{0x41}; // longer than a record may be
    below.arrives(std::span(wire).first(cut));
    below.arrives(std::span(wire).subspan(cut));
    REQUIRE(in.gather(below));
    CHECK_EQ(in.record().size(), head);
    in.dropped();
    CHECK(in.empty());
    CHECK_EQ(below.lent, 0u);
  }
}

TEST_CASE("received records: a taken part outlives the stream, and its memory goes back with it") {
  const std::uint64_t before = blocks_out();
  for (const bool in_piece : {true, false}) {
    pieces below;
    lease first, second;
    {
      tls::received_records in;
      bytes wire;
      add_record(wire, 0, 700);
      below.arrives(std::span(wire).first(in_piece ? wire.size() : 300));
      if (!in_piece) {
        REQUIRE(!in.gather(below));
        below.arrives(std::span(wire).subspan(300));
      }
      REQUIRE(in.gather(below));
      open(in);
      const std::byte* const where = in.text().data();
      first = in.take(300);
      second = in.take(100);
      CHECK(first.bytes().data() == where); // given away, not copied
      // What comes now lies elsewhere: a lease is not written into.
      bytes more;
      add_record(more, 700, 2000);
      below.arrives(more);
      REQUIRE(in.gather(below));
      open(in);
      CHECK(is_text(in.text(), 400));
      CHECK_EQ(in.text().size(), 2300u);
    }
    CHECK(is_text(first.bytes(), 0));
    CHECK(is_text(second.bytes(), 300));
    first.reset();
    CHECK(blocks_out() > before);
    CHECK(is_text(second.bytes(), 300));
    second.reset();
    CHECK_EQ(blocks_out(), before);
    CHECK_EQ(below.lent, 0u);
    CHECK(!below.text_left);
  }
}

// Records of every size in pieces of every size against all that a reader may do. The text, and
// each lease until it ends, is what was sent; what is held stays within its bound.
TEST_CASE("received records: whatever the pieces are and the reader does, the text is right") {
  const std::uint64_t before = blocks_out();
  std::uint64_t whole = 0, joined = 0, taken = 0;
  for (std::uint32_t seed = 1; seed <= 400; ++seed) {
    std::mt19937 dice(seed);
    const auto under = [&](std::size_t n) { return static_cast<std::size_t>(dice() % n); };
    bytes wire;
    std::size_t text = 0;
    const std::size_t largest = seed % 3 == 0 ? 40 : seed % 3 == 1 ? 3000 : tls::max_plaintext;
    while (wire.size() < 60'000) {
      const std::size_t size = under(6) == 0 ? 0 : under(largest) + 1;
      add_record(wire, text, size);
      text += size;
      if (seed % 3 == 0 && text > 3000)
        break;
    }
    pieces below;
    tls::received_records in;
    struct kept {
      lease of;
      std::size_t from;
    };
    std::vector<kept> leases;
    const std::size_t piece = std::size_t{1} << under(15);
    std::size_t sent = 0, at = 0; // on the wire; consumed of the text
    bool right = true;
    while (at < text) {
      if (sent < wire.size() && under(2) == 0) {
        const std::size_t n = std::min(wire.size() - sent, under(piece) + 1);
        below.arrives(std::span(wire).subspan(sent, n));
        sent += n;
      }
      if (in.text().size() < 30'000 && under(3) != 0) {
        if (in.gather(below)) {
          ++(below.lent != 0 && in.text().empty() ? whole : joined);
          right &= in.gather(below);
          open(in);
        } else {
          right &= below.come.empty();
        }
      }
      if (under(3) == 0) {
        in.settle();
        right &= in.block_bytes() <= 4 * (in.text().size() + in.record().size() + 64) + 64;
      }
      right &= is_text(in.text(), at);
      if (!in.text().empty() && under(2) == 0) {
        const std::size_t n = under(4) == 0 ? in.text().size() : under(in.text().size()) + 1;
        if (under(3) == 0 && leases.size() < 5) {
          leases.push_back({in.take(n), at});
          ++taken;
        } else {
          in.consume(n);
        }
        at += n;
        right &= is_text(in.text(), at);
      }
      if (!leases.empty() && under(4) == 0) {
        const std::size_t which = under(leases.size());
        right &= is_text(leases[which].of.bytes(), leases[which].from);
        leases.erase(leases.begin() + static_cast<std::ptrdiff_t>(which));
      }
      if (!right)
        break;
    }
    if (!right)
      std::printf("seed %u\n", seed);
    REQUIRE(right);
    for (const kept& k : leases)
      CHECK(is_text(k.of.bytes(), k.from));
    leases.clear();
    in.clear();
    CHECK_EQ(below.lent, 0u);
    CHECK(!below.text_left);
    CHECK_EQ(blocks_out(), before);
  }
  CHECK(whole > 300 && joined > 300 && taken > 300);
}
