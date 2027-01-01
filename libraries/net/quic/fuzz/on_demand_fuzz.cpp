// Fuzzes a QUIC connection whose memory comes on demand (connection_memory.hpp) against one with
// fixed storage. Two pairs of a client and a server over quic's in-memory harness, one of each
// storage and otherwise alike (seed, keys, clock), finish their handshakes; then both get the
// same 1-RTT packets and writes, made from the input. Of the pair on demand, each side's pool has
// 0 to 4 rings.
//
// The input: an octet, whose value modulo 5 is the number of rings, then records
// [control][length][octets], raw, or, when the first octet is 'X', all of it as the hex text
// after it (whitespace ignored: the hand-written seeds). Control bit 0: for the client (else the
// server); bit 1: 50 ms pass after the record; bit 2: the octets are a write of that side's
// program, [stream][bytes] (stream 255: open one, of the kind that the next octet's lowest bit
// says), else a packet's frames; bit 3: a write ends its stream, and a packet's bytes are left
// unread. At most 64 records. Neither side hears the other: each takes only what the input sends.
//
// A first octet 'L' before all of this gives both servers a larger_datagrams: each has sent a file
// and its datagrams are larger ones when the input starts. Bit 4 then makes a write of the server's
// 4,000 octets long, whatever the input has, so that there are full datagrams to lose.
//
// Invariants: a write that finds no ring (stats::no_memory) changed nothing, so the other pair
// does not get it. A packet that lacks one counted in part: the pair on demand gets its frames
// again under the next number, with rings enough, and the other pair gets them once, under that
// number. After each record both pairs are the same: state, reason of the close, events, bytes
// read, bytes sent, and what is acknowledged. Once all is read and both are closed, no ring is
// left. (Events are compared sorted, and packets by their bytes in all. Key updates are left
// out: without a ring the key before is gone, and late packets with it.)
//
// Forgiven: a packet that ends the connection does not come again. When rings were short, a
// frame before the one that broke the rule may have been skipped, so from there on only the
// states and the reasons are compared, and that no ring is left. If that packet did lack a
// ring, the skipped frame can have broken a rule too, and the reasons' codes may differ. The
// same when the skipped frame breaks it as it comes again: what stood behind it in the packet
// (a RESET_STREAM) has counted then, and not in the other pair.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <tuple>
#include <vector>
#include <vtr/quic/larger_datagrams.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/quic/testing/packets.hpp>
#include <vtr/testing/cpu_aes.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {

constexpr std::size_t max_records = 64;
// Of a stream, and of the CRYPTO data after the handshake, for which one storage has a ring of
// its own size and the other one of the streams'.
constexpr std::uint32_t ring = 4096;
using lean_storage = pooled_connection_storage<16, ring, ring, 64, (std::size_t{1} << 18)>;
struct fixed_storage : connection_storage<16, ring, ring, 64> {
  // The harness lets a server's TLS session go after the handshake when its storage has this
  // name. After that a client's CRYPTO data ends the connection, so it goes on both sides.
  static constexpr bool handshakes = true;
};
// The same with a search for larger datagrams.
template <class Storage>
struct searching : Storage {
  larger_datagrams larger;
  connection_memory memory() noexcept {
    connection_memory all = Storage::memory();
    all.larger = &larger;
    return all;
  }
};

// The portable cipher was most of an input's time.
crypto::cpu_features cpu() noexcept { return vtr::testing::cpu_aes<crypto::cpu_features>(); }

[[noreturn]] void differs(const char* what) {
  std::fprintf(stderr, "on demand and fixed storage differ: %s\n", what);
  __builtin_trap();
}

int hex_digit(std::uint8_t c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

// The input's octets: `in` itself, or its hex text decoded (a digit left over is dropped).
std::vector<std::byte> octets_of(std::span<const std::uint8_t> in) {
  std::vector<std::byte> out;
  if (in.empty() || in[0] != 'X') {
    for (const std::uint8_t octet : in)
      out.push_back(static_cast<std::byte>(octet));
    return out;
  }
  int high = -1;
  for (const std::uint8_t c : in.subspan(1)) {
    const int digit = hex_digit(c);
    if (digit < 0)
      continue;
    if (high >= 0)
      out.push_back(static_cast<std::byte>(high * 16 + digit));
    high = high < 0 ? digit : -1;
  }
  return out;
}

using event_key = std::tuple<int, stream_id, std::uint64_t>;

// What a program sees of one side.
struct seen {
  std::vector<event_key> events;
  std::vector<std::byte> read;
  friend bool operator==(const seen&, const seen&) = default;
};

void same(const seen& lean, const seen& fixed) {
  if (lean == fixed)
    return;
  for (const seen* one : {&lean, &fixed}) {
    std::fprintf(stderr, "%s: %zu bytes read, events (kind, stream, code)",
                 one == &lean ? "on demand" : "fixed", one->read.size());
    for (const auto& [kind, stream, code] : one->events)
      std::fprintf(stderr, " (%d, %llu, %llu)", kind, static_cast<unsigned long long>(stream),
                   static_cast<unsigned long long>(code));
    std::fputc('\n', stderr);
  }
  differs("events or bytes read");
}

template <class Storage>
struct pair_of {
  static constexpr bool searches = requires(Storage& s) { s.larger; };
  basic_harness<Storage> link;
  std::array<packet_key, 2> keys; // of the packets to the server, and to the client
  std::array<std::vector<std::byte>, 2> cids;
  std::vector<stream_id> unread; // streams with bytes that a record left

  pair_of() {
    // Never closed for want of a ring: the other pair would not be.
    link.ccfg->ring_timeout = link.scfg->ring_timeout = duration::zero();
    link.ccfg->cpu = link.scfg->cpu = cpu();
    if constexpr (searches)
      link.ccfg->max_udp_payload_size = 1500;
    link.reconfigure_server();
    link.record = true;
    if (!link.handshake())
      __builtin_trap(); // the double's handshake on a clean link always completes
    // One exchange each way, so that both sides have a 1-RTT packet in the log.
    const auto id = link.client.open_stream(stream_kind::bidi);
    if (!id || !exchange(link.client, link.server, *id) || !exchange(link.server, link.client, *id))
      __builtin_trap();
    if constexpr (searches)
      find_larger(*id);
    if (!link.settle(time::milliseconds(300)))
      __builtin_trap();
    for (const auto& [way, bytes] : link.log)
      if (bytes.size() >= 9 && !is_long_header(bytes[0]))
        cids[way == dir::to_client].assign(bytes.begin() + 1, bytes.begin() + 9);
    link.record = false;
    const cipher_suite suite = link.opts.client_tls.suite;
    if (cids[0].size() != 8 || cids[1].size() != 8 ||
        !keys[0].install(suite, link.ctls.secret(level::application, true), cpu()) ||
        !keys[1].install(suite, link.stls.secret(level::application, true), cpu()))
      __builtin_trap();
    link.tap = [](dir, std::vector<std::byte>&) { return false; };
    (void)look(link.client, true);
    (void)look(link.server, true);
  }

  bool exchange(connection& from, connection& to, stream_id id) {
    const std::byte one[] = {std::byte{1}};
    if (!from.write(id, one, io::flush))
      return false;
    return link.run_until([&] {
      std::array<std::byte, 8> into{};
      bool fin = false;
      const auto got = to.read(id, into, fin);
      return got && *got == 1;
    });
  }

  // The server sends 40,000 octets, which the client reads: its search ends with larger datagrams.
  void find_larger(stream_id id) {
    const std::vector<std::byte> file(40'000);
    std::size_t written = 0, got = 0;
    const bool arrived = link.run_until([&] {
      if (written < file.size())
        written += link.server.write(id, std::span(file).subspan(written), io::flush).value_or(0);
      std::array<std::byte, 2048> into{};
      bool fin = false;
      while (const auto n = link.client.read(id, into, fin).value_or(0))
        got += n;
      return got == file.size();
    });
    const larger_datagrams& search = link.ss.front().larger;
    if (!arrived || !link.settle(time::milliseconds(100)) || search.probes() != 1 ||
        search.probes_lost() != 0)
      __builtin_trap();
  }

  connection& side(bool client) { return client ? link.client : link.server; }

  void packet(bool to_client, std::uint64_t number, std::span<const std::byte> frames) {
    link.inject(to_client ? dir::to_client : dir::to_server,
                seal_packet(keys[to_client], packet_type::one_rtt, cids[to_client], {}, number,
                            frames, 0, false));
  }

  // The events of one side, sorted, and unless they are `left` the bytes of its streams.
  seen look(connection& c, bool left) {
    seen out;
    event e;
    while (c.poll_event(e)) {
      out.events.emplace_back(static_cast<int>(e.kind), e.stream, e.code);
      if (&c == &link.server && e.kind == event_kind::readable)
        unread.push_back(e.stream);
      else if (e.kind == event_kind::readable)
        unread.push_back(e.stream | client_side);
    }
    std::ranges::sort(out.events);
    std::ranges::sort(unread);
    unread.erase(std::unique(unread.begin(), unread.end()), unread.end());
    if (left)
      return out;
    const bool client = &c == &link.client;
    std::erase_if(unread, [&](stream_id marked) {
      if (((marked & client_side) != 0) != client)
        return false;
      if (c.state() != conn_state::closed) // then its rings are gone, and what was in them
        read_all(c, marked & ~client_side, out.read);
      return true;
    });
    return out;
  }

private:
  static constexpr stream_id client_side = stream_id{1} << 63; // no stream ID has that bit

  static void read_all(connection& c, stream_id id, std::vector<std::byte>& into) {
    for (;;) {
      std::array<std::byte, 700> piece{};
      bool fin = false;
      const auto got = c.read(id, piece, fin);
      into.push_back(static_cast<std::byte>(!got ? 2 : fin ? 1 : 0));
      if (got)
        into.insert(into.end(), piece.begin(), piece.begin() + static_cast<std::ptrdiff_t>(*got));
      if (!got || *got == 0 || fin)
        return;
    }
  }
};

// One write of a program; what became of it, as a number that can be compared.
std::int64_t write_of(connection& c, std::span<const std::byte> octets, bool ends) {
  if (octets.empty())
    return 0;
  const auto which = static_cast<stream_id>(octets[0]);
  const auto rest = octets.subspan(1);
  if (which == 255) {
    const bool uni = !rest.empty() && (rest[0] & std::byte{1}) != std::byte{0};
    const auto id = c.open_stream(uni ? stream_kind::uni : stream_kind::bidi);
    return id ? static_cast<std::int64_t>(*id) : -1 - static_cast<std::int64_t>(id.error());
  }
  const auto n = c.write(which, rest, ends ? io::flush | io::end : io::flush);
  return n ? static_cast<std::int64_t>(*n) : -1 - static_cast<std::int64_t>(n.error());
}

// `ended`: by a packet of which a frame may have been skipped; `skipped`: one was.
void compare(connection& lean, connection& fixed, bool ended, bool skipped) {
  if (lean.state() != fixed.state())
    differs("state");
  const close_info& a = lean.close_reason();
  const close_info& b = fixed.close_reason();
  if ((a.code != b.code && !skipped) || a.local != b.local || a.app != b.app)
    differs("reason of the close");
  if (ended)
    return;
  if (lean.statistics().bytes_sent != fixed.statistics().bytes_sent)
    differs("bytes sent");
  for (stream_id id = 0; id < 64; ++id)
    if (lean.send_acknowledged(id) != fixed.send_acknowledged(id) ||
        lean.unacknowledged(id) != fixed.unacknowledged(id))
      differs("what is acknowledged");
}

template <class Lean, class Fixed>
void run(std::span<const std::byte> in) {
  if (in.empty())
    return;
  pair_of<Lean> lean;
  pair_of<Fixed> fixed;
  if (lean.cids != fixed.cids || lean.link.now != fixed.link.now)
    differs("the handshake");
  const std::size_t rings = static_cast<std::size_t>(in[0]) % 5;
  std::array<std::vector<lease>, 2> held; // the server's rings, and the client's
  std::array<bool, 2> ended{}, skipped{}; // the header's "Forgiven", for each side
  const auto storage_of = [&](bool client) -> Lean& {
    return client ? lean.link.cs.front() : lean.link.ss.front();
  };
  const auto leave_few = [&](bool client) {
    held[client] = lean_storage::take_all(storage_of(client).rings);
    held[client].resize(held[client].size() - std::min(rings, held[client].size()));
  };
  for (const bool client : {false, true}) {
    if (storage_of(client).rings.stats().live_bytes != 0)
      differs("an idle connection holds a ring");
    leave_few(client);
  }
  const auto same_again = [&](bool client, bool left) {
    const seen one = lean.look(lean.side(client), left);
    const seen other = fixed.look(fixed.side(client), left);
    if (!ended[client])
      same(one, other);
    compare(lean.side(client), fixed.side(client), ended[client], skipped[client]);
  };
  const auto settle = [&](duration time) {
    if (!lean.link.settle(time) || !fixed.link.settle(time))
      __builtin_trap(); // a flood, or events due without end
    lean.link.now = fixed.link.now = std::max(lean.link.now, fixed.link.now);
  };
  std::uint64_t number = 1'000'000; // past every packet number that the real packets used
  std::size_t at = 1;
  for (std::size_t n = 0; n < max_records && at + 2 <= in.size(); ++n) {
    const auto control = static_cast<std::uint8_t>(in[at]);
    const std::size_t length =
        std::min<std::size_t>(static_cast<std::uint8_t>(in[at + 1]), in.size() - at - 2);
    auto octets = in.subspan(at + 2, length);
    at += 2 + length;
    const bool client = (control & 1) != 0;
    std::vector<std::byte> many;
    if (pair_of<Lean>::searches && !client && (control & 20) == 20 && length != 0) {
      many.resize(4'001);
      many[0] = octets[0]; // the stream
      octets = many;
    }
    const bool eighth = (control & 8) != 0;
    connection& target = lean.side(client);
    const std::uint64_t refused = target.statistics().no_memory;
    if ((control & 4) != 0) {
      const std::int64_t wrote = write_of(target, octets, eighth);
      if (target.statistics().no_memory == refused &&
          write_of(fixed.side(client), octets, eighth) != wrote)
        differs("a write");
    } else {
      const bool went_on = target.state() == conn_state::established;
      lean.packet(client, number, octets);
      if (went_on && target.state() != conn_state::established) {
        ended[client] = true;
        skipped[client] = target.statistics().no_memory != refused;
      } else if (target.statistics().no_memory != refused) {
        held[client].clear();
        lean.packet(client, ++number, octets);
        if (target.statistics().no_memory != refused + 1)
          differs("no ring though all are free");
        if (went_on && target.state() != conn_state::established)
          ended[client] = skipped[client] = true;
        leave_few(client);
      }
      fixed.packet(client, number++, octets);
    }
    if ((control & 2) != 0)
      settle(time::milliseconds(50));
    for (const bool which : {false, true})
      same_again(which, eighth && (control & 4) == 0);
  }
  settle(time::milliseconds(300));
  for (const bool which : {false, true}) {
    same_again(which, false);
    lean.side(which).close(0, {});
  }
  if (!lean.link.settle(time::seconds(30)))
    __builtin_trap();
  for (const bool client : {false, true}) {
    held[client].clear();
    if (lean.side(client).state() != conn_state::closed ||
        storage_of(client).rings.stats().live_bytes != 0)
      differs("a closed connection holds a ring");
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::span<const std::uint8_t> in(data, size);
  if (!in.empty() && in[0] == 'L')
    run<searching<lean_storage>, searching<fixed_storage>>(octets_of(in.subspan(1)));
  else
    run<lean_storage, fixed_storage>(octets_of(in));
  return 0;
}
