// Fuzzes an open QUIC connection: a client and a server over quic's in-memory harness
// (vtr/quic/testing/harness.hpp) finish their handshake with the test double
// (fake_tls.hpp), which hands each side's 1-RTT secrets to this target, and the input
// then becomes 1-RTT packets sealed with those keys (vtr/quic/testing/packets.hpp), each
// delivered to the server or the client: every frame type at the application level, on
// a connection whose streams, flow control, connection IDs and recovery are live.
//
// The input is records, each [control][length][frames], read as raw octets, or, when the
// first octet is 'X', as the hex text after it (whitespace ignored: the hand-written
// seeds). Control bit 0: the packet goes to the client (else to the server); bit 1: the
// harness runs (both sides answer) for 50 ms of virtual time before the next record; bit
// 2: the sender updates its keys first (RFC 9001 6: the next keys, the other key phase);
// bit 3: the key phase bit sent is the wrong one for the keys. At most 64 records. The
// server's own datagrams to the client are dropped once the input starts (see `tap`).
//
// A first octet 'L' before all of this gives the server a larger_datagrams: it has sent a file and
// its datagrams are larger ones when the input starts. Control bit 4 then lets it write 8 KiB
// more, whose packets are acknowledged or lost as the input says.
//
// Invariants: no reads outside the input or the buffers (the sanitizers); neither side
// floods the link or keeps events due without end (the harness's settle); and both
// connections keep working: their sends fit, their timers advance, their events and
// streams drain.
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <vector>
#include <vtr/quic/larger_datagrams.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/quic/testing/packets.hpp>

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;

namespace {

// A connection's storage that asks for larger datagrams.
struct searching : storage {
  larger_datagrams larger;
  connection_memory memory() noexcept {
    connection_memory all = storage::memory();
    all.larger = &larger;
    return all;
  }
};

constexpr std::size_t max_records = 64;

int hex_digit(std::uint8_t c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

// The records' octets: `in` itself, or its hex text decoded (a digit left over is dropped).
std::vector<std::byte> records_of(std::span<const std::uint8_t> in) {
  if (in.empty() || in[0] != 'X')
    return {reinterpret_cast<const std::byte*>(in.data()),
            reinterpret_cast<const std::byte*>(in.data()) + in.size()};
  std::vector<std::byte> out;
  int high = -1;
  for (std::size_t i = 1; i < in.size(); ++i) {
    const int digit = hex_digit(in[i]);
    if (digit < 0)
      continue;
    if (high < 0) {
      high = digit;
    } else {
      out.push_back(static_cast<std::byte>(high * 16 + digit));
      high = -1;
    }
  }
  return out;
}

// The destination connection IDs each side's short headers carry, from the harness's log.
struct cids {
  std::vector<std::byte> server, client;
};
template <class Storage>
cids learn(const basic_harness<Storage>& pair) {
  cids out;
  for (const auto& [way, bytes] : pair.log) {
    if (bytes.empty() || is_long_header(bytes[0]) || bytes.size() < 9)
      continue;
    auto& cid = way == dir::to_server ? out.server : out.client;
    cid.assign(bytes.begin() + 1, bytes.begin() + 9);
  }
  return out;
}

// Reads what `c` has on its streams and its events; true when it is still usable.
void drain(connection& c) {
  event e;
  while (c.poll_event(e)) {
    if (e.kind != event_kind::readable)
      continue;
    std::array<std::byte, 512> b{};
    for (int i = 0; i < 16; ++i) {
      bool fin = false;
      const auto r = c.read(e.stream, b, fin);
      if (!r || *r == 0 || fin)
        break;
    }
  }
}

void check_sends(connection& c, instant now) {
  std::array<std::byte, 1500> out{};
  for (int i = 0; i < 4; ++i) {
    const auto s = c.send(out, now);
    if (s.size > out.size())
      __builtin_trap();
    if (s.size == 0)
      break;
  }
}

// The server sends 40,000 octets, which the client reads: its search ends with larger datagrams.
void find_larger(basic_harness<searching>& pair, stream_id id) {
  const std::vector<std::byte> file(40'000);
  std::size_t written = 0, got = 0;
  const bool arrived = pair.run_until([&] {
    if (written < file.size())
      written += pair.server.write(id, std::span(file).subspan(written), io::flush).value_or(0);
    std::array<std::byte, 2048> b{};
    bool fin = false;
    while (const auto n = pair.client.read(id, b, fin).value_or(0))
      got += n;
    return got == file.size();
  });
  const larger_datagrams& search = pair.ss.front().larger;
  if (!arrived || !pair.settle(time::milliseconds(100)) || search.probes() != 1 ||
      search.probes_lost() != 0)
    __builtin_trap();
}

template <class Storage>
void run(std::span<const std::byte> in) {
  constexpr bool larger = std::is_same_v<Storage, searching>;
  basic_harness<Storage> pair;
  if constexpr (larger)
    pair.ccfg->max_udp_payload_size = 1500;
  pair.record = true;
  if (!pair.handshake())
    __builtin_trap(); // the double's handshake on a clean link always completes
  // One exchange each way, so both sides have a 1-RTT packet in the log and a stream open.
  const auto id = pair.client.open_stream(stream_kind::bidi);
  if (!id)
    __builtin_trap();
  const std::byte one[] = {std::byte{1}};
  (void)pair.client.write(*id, one, io::flush);
  const bool read = pair.run_until([&] {
    std::array<std::byte, 8> b{};
    bool fin = false;
    const auto r = pair.server.read(*id, b, fin);
    return r && *r == 1;
  });
  (void)pair.server.write(*id, one, io::flush);
  const bool answered = pair.run_until([&] {
    std::array<std::byte, 8> b{};
    bool fin = false;
    const auto r = pair.client.read(*id, b, fin);
    return r && *r == 1;
  });
  if (!read || !answered)
    __builtin_trap();
  if constexpr (larger)
    find_larger(pair, *id);
  const cids ids = learn(pair);
  pair.record = false;
  if (ids.server.size() != 8 || ids.client.size() != 8)
    __builtin_trap();
  const cipher_suite suite = pair.opts.client_tls.suite;
  // The keys each direction's packets are sealed with: [0] to the server (the client's
  // write secret), [1] to the client; of each pair, the one of key phase `phases[way]`
  // (a key is not copied: an update derives the other of the pair).
  std::array<std::array<packet_key, 2>, 2> keys;
  std::array<bool, 2> phases{};
  if (!keys[0][0].install(suite, pair.ctls.secret(level::application, true)) ||
      !keys[1][0].install(suite, pair.stls.secret(level::application, true)))
    __builtin_trap();
  // Each side acknowledges the injected packets, which its peer never sent: the peer
  // would close at the first such ACK (RFC 9000 13.1). So the server's datagrams to the
  // client are dropped from here on, and the client's to the server once a packet has
  // been injected into the client: each side takes only what the input sends it.
  bool client_injected = false;
  pair.tap = [&client_injected](dir way, std::vector<std::byte>&) {
    return way == dir::to_server && !client_injected;
  };
  std::uint64_t pn = 1'000'000; // past every packet number the real packets used
  std::size_t at = 0;
  for (std::size_t n = 0; n < max_records && at + 2 <= in.size(); ++n) {
    const auto control = static_cast<std::uint8_t>(in[at]);
    const std::size_t length =
        std::min<std::size_t>(static_cast<std::uint8_t>(in[at + 1]), in.size() - at - 2);
    const std::span<const std::byte> frames(in.data() + at + 2, length);
    at += 2 + length;
    const bool client_bound = (control & 1) != 0;
    const std::size_t way = client_bound ? 1 : 0;
    client_injected = client_injected || client_bound;
    if ((control & 4) != 0) { // a key update (RFC 9001 6): the next keys, the other phase
      if (!keys[way][phases[way] ? 1 : 0].next(keys[way][phases[way] ? 0 : 1]))
        __builtin_trap();
      phases[way] = !phases[way];
    }
    const bool phase = phases[way] != ((control & 8) != 0);
    const auto packet =
        seal_packet(keys[way][phases[way] ? 1 : 0], packet_type::one_rtt,
                    client_bound ? ids.client : ids.server, {}, pn++, frames, 0, phase);
    if (larger && (control & 16) != 0) {
      const std::array<std::byte, 8192> more{};
      (void)pair.server.write(*id, more, io::flush);
      (void)pair.flush();
    }
    pair.inject(client_bound ? dir::to_client : dir::to_server, packet);
    if ((control & 2) != 0 && !pair.settle(time::milliseconds(50)))
      __builtin_trap(); // a flood, or events due without end: a bug either way
    drain(pair.server);
    drain(pair.client);
  }
  if (!pair.settle(time::milliseconds(300)))
    __builtin_trap();
  for (connection* c : {&pair.client, &pair.server}) {
    check_sends(*c, pair.now);
    const auto t = c->next_timeout();
    if (t != instant::max())
      c->on_timeout(t);
    drain(*c);
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::span<const std::uint8_t> in(data, size);
  if (!in.empty() && in[0] == 'L')
    run<searching>(records_of(in.subspan(1)));
  else
    run<storage>(records_of(in));
  return 0;
}
