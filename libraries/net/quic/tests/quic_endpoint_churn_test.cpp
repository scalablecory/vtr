// An endpoint whose clients come, move, close and vanish at random, asked for each datagram the
// same as a plain model that looks at every connection (plain_endpoint.hpp).
//
// What the world leaves out: loss of memory (nothing here allocates), other versions
// (endpoint_test.cpp), and more than one socket of the server's.
#include <array>
#include <memory>
#include <set>
#include <string>
#include <vtr/quic/testing/fake_tls.hpp>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>

#include "plain_endpoint.hpp"
#include "util.hpp"

using namespace vtr;
using namespace quic_test;
using vtr::quic::testing::fake_tls;
using vtr::quic::testing::fake_tls_options;

namespace {

// What the runs of a search came through, so that none of it is missing without a word.
enum class seen : std::uint8_t {
  routed,            // a datagram on its way to its connection
  live_id,           // an ID that is somebody's, from anywhere
  old_id,            // one that was somebody's and is nobody's any more
  invented_id,       // one that never was
  record_answers,    // a closed connection's record says again that it closed
  record_is_silent,  // ... or not, for the address or the count
  reset_taken,       // a client's stateless reset ends its connection
  reset_from_others, // the same bytes from another address do not
  retry,             // no place without a token
  bad_token,         // a token from another address, or too old
  into_free,         // a client gets a place that is free,
  into_closing,      // ... a closing connection's,
  into_unproven,     // ... one's that closed before its address was proven,
  into_unvalidated,  // ... or an unvalidated handshake's,
  told,              // whose client is told so
  put_off,           // no answer, while those handshakes are young
  refused,           // no place at all
  tls_refused,       // the TLS factory gives no session
  dropped,           // a late packet of a handshake that is over
  shared_address,    // a client whose address another connection has too
  moved,             // a connection's client came from a new address
  count
};
struct tally {
  std::array<std::uint64_t, static_cast<std::size_t>(seen::count)> of{};
  void operator()(seen what) { ++of[static_cast<std::size_t>(what)]; }
};

constexpr std::size_t places = 6, clients = 14, records = 3;
constexpr std::size_t id_size = 8;
using small_storage = connection_storage<2, 64, 1024, 8>;

struct side {
  small_storage memory;
  connection conn{memory.memory()};
  fake_tls tls;
};
struct flight {
  bool to_server;
  path_address other; // the client's end
  std::vector<std::byte> bytes;
};

class world {
public:
  world(sim::trial& t, tally& tallied)
      : t_(t), dice_(t.dice()), tally_(tallied), entropy_(t.seed()) {
    for (std::size_t i = 0; i < places; ++i)
      slots_[i] = &servers_[i].conn;
    endpoint_config ec{.connection = settings(server_key_), .tls = {this, &world::session}};
    ec.retry_reserve = t.seed() % 3;
    plain_ = {slots_, closed_, ec.retry_reserve, since_, proven_};
    ep_.emplace(ec, std::span<connection* const>(slots_), closed_);
  }

  void live(int steps) {
    for (int i = 0; i < steps; ++i) {
      step();
      note_ids();
      probe();
    }
  }

private:
  config settings(std::span<const std::byte, 32> key) {
    config cfg{.entropy = random::entropy_ref(entropy_), .static_key = key};
    cfg.max_streams_bidi = cfg.max_streams_uni = 1;
    return cfg;
  }
  static tls_session* session(void* ctx, std::size_t slot) noexcept {
    auto* w = static_cast<world*>(ctx);
    if (w->tls_refuses_)
      return nullptr;
    fake_tls& tls = w->servers_[slot].tls;
    tls = fake_tls(fake_tls_options{.side = role::server, .seed = 2});
    return &tls;
  }

  // Two clients live at each address, as connections of one socket do. A client's port says
  // through which of its two sockets (the last digit) and which NAT mapping it goes.
  path_address address(std::size_t client, unsigned local) const {
    return quic::testing::addr(
        static_cast<std::uint8_t>(1 + client / 2),
        static_cast<std::uint16_t>(10000 + mapping_[client / 2] * 10 + local));
  }
  static std::vector<std::byte> copy(std::span<const std::byte> b) { return {b.begin(), b.end()}; }
  static std::string text(std::span<const std::byte> id) { return to_hex(id); }

  void step() {
    const std::uint64_t what = dice_.below(100);
    const std::size_t i = dice_.below(clients), j = dice_.below(places);
    connection& c = clients_[i].conn;
    connection& s = servers_[j].conn;
    const bool gone = c.state() == conn_state::idle || c.state() == conn_state::closed;
    // In a third of the worlds hardly anybody leaves, so that connections grow old.
    const bool leaves = t_.seed() % 3 != 0 || dice_.chance(0.1);
    if (what < 52) {
      for (int n = 0; n < 3; ++n)
        deliver();
    } else if (what < 62) {
      if (gone)
        connect(i);
    } else if (what < 64) {
      if (leaves)
        c.reset(); // it vanishes without a word
    } else if (what < 67) {
      if (leaves)
        c.close(1);
      pump_client(i);
    } else if (what < 69) {
      if (leaves && s.state() != conn_state::idle)
        s.close(2);
      pump_server(j);
    } else if (what < 72) {
      mapping_[i / 2] = (mapping_[i / 2] + 1) % 100;
    } else if (what < 79) {
      (void)c.migrate(static_cast<std::uint8_t>(1 - c.local_path()));
      pump_client(i);
    } else if (what < 87) {
      (void)c.ping();
      pump_client(i);
    } else if (what < 90) {
      reset_by_client(j);
    } else if (what < 92) {
      again_from_elsewhere();
    } else if (const time::instant end = closed_[dice_.below(records)].until;
               dice_.chance(0.2) && end > now_) {
      pass(end - now_ - time::nanoseconds(static_cast<std::int64_t>(dice_.below(2))));
    } else if (dice_.chance(0.02)) {
      pass(time::seconds(static_cast<std::int64_t>(1 + dice_.below(40))));
    } else if (dice_.chance(0.1)) { // about as long as an unproven handshake keeps its place
      pass(endpoint::unproven_for + time::milliseconds(static_cast<std::int64_t>(dice_.below(5))) -
           time::milliseconds(2));
    } else {
      pass(time::milliseconds(static_cast<std::int64_t>(1 + dice_.below(20))));
    }
  }

  void connect(std::size_t i) {
    side& at = clients_[i];
    at.conn.reset();
    at.tls = fake_tls(fake_tls_options{.seed = static_cast<std::uint8_t>(dice_.next())});
    if (!at.conn.connect(settings(client_key_), at.tls, server_, now_))
      return;
    pump_client(i);
  }
  // A client's Initials are kept for again_from_elsewhere, and the ID that each names itself by.
  void keep_initial(const flight& f) {
    header h;
    if (parse_header(f.bytes, id_size, h) != header_status::ok || h.type != packet_type::initial)
      return;
    first_ids_.insert(text(h.scid));
    if (initials_.size() == 20)
      initials_.erase(initials_.begin());
    initials_.push_back(f);
  }

  void send_away(flight f) {
    if (dice_.chance(0.05))
      return; // lost
    if (dice_.chance(0.05))
      wire_.push_back(f);
    wire_.push_back(std::move(f));
  }
  void pump_client(std::size_t i) {
    connection& c = clients_[i].conn;
    std::array<std::byte, 1500> out{};
    for (int n = 0; n < 16; ++n) {
      const auto d = c.send(out, now_);
      if (d.size == 0)
        break;
      flight f{true, address(i, d.local), copy(std::span(out).first(d.size))};
      keep_initial(f);
      send_away(std::move(f));
    }
    drain(c);
  }
  void pump_server(std::size_t j) {
    connection& s = servers_[j].conn;
    std::array<std::byte, 1500> out{};
    for (int n = 0; n < 16; ++n) {
      const auto d = s.send(out, now_);
      if (d.size == 0)
        break;
      send_away({false, d.to, copy(std::span(out).first(d.size))});
    }
    drain(s);
  }
  static void drain(connection& c) {
    event e;
    while (c.poll_event(e)) {
    }
  }

  // One of the oldest datagrams on the way arrives.
  void deliver() {
    if (wire_.empty())
      return;
    const auto at = wire_.begin() + static_cast<std::ptrdiff_t>(
                                        dice_.below(std::min<std::size_t>(wire_.size(), 6)));
    flight f = std::move(*at);
    wire_.erase(at);
    if (f.to_server) {
      hand(std::move(f.bytes), f.other, nullptr);
      return;
    }
    header h;
    if (parse_header(f.bytes, id_size, h) == header_status::malformed)
      return;
    for (std::size_t i = 0; i < clients; ++i) {
      connection& c = clients_[i].conn;
      // Whose ID it has; a stateless reset has nobody's, and goes to who is at that address.
      if (!c.owns_cid(h.dcid) && (is_long_header(f.bytes[0]) || !f.other.same_host(address(i, 0)) ||
                                  known_to_a_client(h.dcid)))
        continue;
      c.receive(copy_of(f.bytes), server_, static_cast<std::uint8_t>(f.other.port % 10), now_);
      pump_client(i);
    }
  }
  std::span<std::byte> copy_of(std::span<const std::byte> b) {
    scratch_ = copy(b);
    return scratch_;
  }
  bool known_to_a_client(std::span<const std::byte> id) const {
    return std::any_of(clients_.begin(), clients_.end(),
                       [id](const side& s) { return s.conn.owns_cid(id); });
  }

  // A client that lost its state answers what the server just sent it, as RFC 9000 10.3 has it;
  // or somebody else sends the same bytes.
  void reset_by_client(std::size_t j) {
    connection& s = servers_[j].conn;
    if (s.state() != conn_state::established || !s.ping())
      return;
    std::array<std::byte, 1500> out{};
    const auto d = s.send(out, now_);
    if (d.size == 0 || is_long_header(out[0]))
      return;
    const auto id = std::span<const std::byte>(out).subspan(1, id_size);
    send_away({false, d.to, copy(std::span(out).first(d.size))});
    std::vector<std::byte> reset(43);
    for (std::byte& b : reset)
      b = static_cast<std::byte>(dice_.next());
    reset[0] = (reset[0] & std::byte{0x3f}) | std::byte{0x40};
    stateless_reset_token(client_key_, id, std::span(reset).last<reset_token_size>());
    path_address from = s.peer_address();
    const bool elsewhere = dice_.chance(0.3);
    if (elsewhere)
      from.port = static_cast<std::uint16_t>(from.port + 5);
    // A client's first ID comes without a token (18.2), so nothing ends then.
    const bool has_token = !first_ids_.contains(text(id));
    if (has_token)
      tally_(elsewhere ? seen::reset_from_others : seen::reset_taken);
    hand(std::move(reset), from, has_token ? &s : nullptr);
  }

  // An old first datagram, or one with a token, from an address that did not send it.
  void again_from_elsewhere() {
    if (initials_.empty())
      return;
    const flight& f = initials_[dice_.below(initials_.size())];
    path_address from = f.other;
    if (dice_.chance(0.7))
      from.host[2] = static_cast<std::byte>(dice_.below(200));
    hand(f.bytes, from, nullptr);
  }

  void pass(time::duration for_this_long) {
    now_ = now_ + for_this_long;
    for (std::size_t j = 0; j < places; ++j)
      if (time_out(servers_[j].conn))
        pump_server(j);
    for (std::size_t i = 0; i < clients; ++i)
      if (time_out(clients_[i].conn))
        pump_client(i);
  }
  bool time_out(connection& c) {
    int n = 0;
    for (; n < 8 && c.next_timeout() <= now_; ++n)
      c.on_timeout(now_);
    return n != 0;
  }

  // Every ID that a connection ever had.
  void note_ids() {
    std::array<connection_id, max_local_cids + 1> ids;
    for (const connection* c : slots_)
      for (std::size_t n = c->routing_cids(ids), k = 0; k < n; ++k)
        if (known_.insert(text(ids[k].bytes())).second)
          ids_.push_back(ids[k]);
  }

  // Asks for IDs that are somebody's, were somebody's, or never were.
  void probe() {
    connection_id invented;
    invented.resize(id_size);
    for (std::byte& b : invented.data())
      b = static_cast<std::byte>(dice_.next());
    ask(invented, seen::invented_id);
    std::array<connection_id, max_local_cids + 1> ids;
    const connection& c = *slots_[dice_.below(places)];
    if (const std::size_t n = c.routing_cids(ids); n != 0)
      ask(ids[dice_.below(n)], seen::live_id);
    // A record's ID, also after its end.
    const closed_connection& record = closed_[dice_.below(records)];
    if (record.cid_count != 0) {
      const connection_id of_it = record.cids[dice_.below(record.cid_count)];
      ask(of_it, now_ < record.until ? seen::live_id : seen::old_id);
    }
    if (!ids_.empty()) {
      const connection_id& old = ids_[dice_.below(ids_.size())];
      ask(old, plain_.owner(old.bytes()) != nullptr ? seen::live_id : seen::old_id);
    }
  }
  void ask(const connection_id& id, seen what) {
    std::vector<std::byte> d(45);
    for (std::byte& b : d)
      b = static_cast<std::byte>(dice_.next());
    d[0] = std::byte{0x41};
    std::copy(id.bytes().begin(), id.bytes().end(), d.begin() + 1);
    tally_(what);
    const std::size_t client = dice_.below(clients); // in an order that each compiler keeps
    const auto port = static_cast<unsigned>(dice_.below(2));
    hand(std::move(d), address(client, port), nullptr);
  }

  // Gives the endpoint a datagram and compares what it does with what the model says.
  void hand(std::vector<std::byte> d, const path_address& from, const connection* reset_of) {
    using kind = expectation::kind;
    tls_refuses_ = dice_.chance(0.03);
    const expectation want = plain_.expect(d, from, now_, *ep_, reset_of, tls_refuses_);
    const std::vector<std::byte> sent = d; // the connection opens it where it lies
    const std::uint64_t moves = migrations(), put_off_before = ep_->statistics().put_off,
                        evicted_before = ep_->statistics().evicted;
    // The IDs of the closing connections, one of which may give up its place.
    std::vector<std::pair<const connection*, connection_id>> of_closing;
    if (want.from == expectation::place::closing)
      for (const connection* c : want.any_of) {
        std::array<connection_id, max_local_cids + 1> ids;
        for (std::size_t n = c->routing_cids(ids), k = 0; k < n; ++k)
          of_closing.emplace_back(c, ids[k]);
      }
    std::array<std::byte, 1500> reply{};
    const auto got = ep_->receive(d, from, now_, reply);
    const auto is_one_of_them = [&] {
      return std::find(want.any_of.begin(), want.any_of.end(), got.conn) != want.any_of.end();
    };
    t_.must(got.accepted == (want.what == kind::accepted),
            "a client is let in: {}, by the model {}", got.accepted, want.what == kind::accepted);
    switch (want.what) {
    case kind::routed:
      t_.must(is_one_of_them(), "a datagram goes to the connection that has its ID");
      tally_(seen::routed);
      if (migrations() != moves)
        tally_(seen::moved);
      break;
    case kind::record:
      t_.must(got.conn == nullptr && got.reply == want.reply,
              "a record answers with {} bytes, by the model {}", got.reply, want.reply);
      tally_(got.reply != 0 ? seen::record_answers : seen::record_is_silent);
      break;
    case kind::reset:
      t_.must(is_one_of_them() && got.conn->state() == conn_state::draining,
              "a client's stateless reset ends its connection");
      break;
    case kind::accepted:
      t_.must(is_one_of_them(), "a new connection gets a slot that may be taken");
      came_in(sent, from, *got.conn, want);
      for (const auto& [was, id] : of_closing)
        t_.must(was != got.conn || plain_.record_of(id.bytes(), now_) != nullptr,
                "each ID of a connection that gave up its place is a record's");
      if (got.reply != 0) {
        t_.must(want.from == expectation::place::unvalidated && got.evicted.host_len != 0,
                "only a handshake that gives way is told so");
        tally_(seen::told);
      }
      break;
    case kind::retry:
      t_.must(got.conn == nullptr && got.reply != 0, "a Retry when places are short");
      tally_(seen::retry);
      break;
    case kind::refused:
      t_.must(got.conn == nullptr &&
                  (got.reply != 0 ||
                   (want.may_be_silent && ep_->statistics().put_off == put_off_before + 1 &&
                    ep_->statistics().evicted > evicted_before)),
              "who gets no place is told");
      tally_(tls_refuses_ ? seen::tls_refused : seen::refused);
      break;
    case kind::put_off:
      t_.must(got.conn == nullptr && got.reply == 0, "who is to come again gets no answer");
      tally_(seen::put_off);
      break;
    case kind::unknown:
      t_.must(got.conn == nullptr && got.reply < sent.size(),
              "nobody gets a datagram with nobody's ID");
      break;
    case kind::bad_token:
    case kind::dropped:
      t_.must(got.conn == nullptr && got.reply == 0, "a stray datagram does nothing");
      tally_(want.what == kind::dropped ? seen::dropped : seen::bad_token);
      break;
    }
    t_.must(ep_->consistent(), "the endpoint's lists and its index say what the connections do");
    if (got.reply != 0)
      send_away({false, got.evicted.host_len != 0 ? got.evicted : from,
                 copy(std::span(reply).first(got.reply))});
    for (std::size_t j = 0; j < places; ++j)
      proven_[j] |= slots_[j]->address_validated();
    if (got.conn != nullptr)
      for (std::size_t j = 0; j < places; ++j)
        if (slots_[j] == got.conn)
          pump_server(j);
    no_id_twice();
  }

  void came_in(std::span<const std::byte> d, const path_address& from, const connection& in,
               const expectation& want) {
    header h;
    t_.must(parse_header(d, id_size, h) == header_status::ok && in.owns_cid(h.dcid),
            "a new connection has the ID that its client chose");
    for (std::size_t j = 0; j < places; ++j)
      if (slots_[j] == &in) {
        since_[j] = now_;
        proven_[j] = false;
      }
    t_.must(in.peer_address() == from, "a new connection knows its client's address");
    tally_(want.from == expectation::place::free       ? seen::into_free
           : want.from == expectation::place::closing  ? seen::into_closing
           : want.from == expectation::place::unproven ? seen::into_unproven
                                                       : seen::into_unvalidated);
    for (const connection* c : slots_)
      if (c != &in && c->state() == conn_state::established && c->peer_address() == from)
        tally_(seen::shared_address);
  }
  void no_id_twice() {
    std::set<std::string> all;
    std::array<connection_id, max_local_cids + 1> ids;
    for (const connection* c : slots_)
      for (std::size_t n = c->routing_cids(ids), k = 0; k < n; ++k)
        t_.must(all.insert(text(ids[k].bytes())).second, "an ID is one connection's: {}",
                text(ids[k].bytes()));
  }
  std::uint64_t migrations() const {
    std::uint64_t n = 0;
    for (const connection* c : slots_)
      n += c->statistics().migrations;
    return n;
  }

  sim::trial& t_;
  sim::rng& dice_;
  tally& tally_;
  random::seeded_source entropy_;
  std::array<std::byte, 32> server_key_{std::byte{1}}, client_key_{std::byte{2}};
  const path_address server_ = quic::testing::addr(250, 443);
  time::instant now_{5'000'000'000};
  std::array<side, places> servers_;
  std::array<side, clients> clients_;
  std::array<unsigned, (clients + 1) / 2> mapping_{};
  std::array<connection*, places> slots_{};
  std::array<time::instant, places> since_{}; // when each was let in
  std::array<bool, places> proven_{};         // whether its client proved an address since
  std::array<closed_connection, records> closed_{};
  plain_endpoint plain_;
  std::optional<endpoint> ep_;
  bool tls_refuses_ = false;
  std::vector<flight> wire_, initials_;
  std::vector<std::byte> scratch_;
  std::set<std::string> known_, first_ids_; // IDs of the server's; the clients' first ones
  std::vector<connection_id> ids_;          // known_, to choose from
};

} // namespace

TEST_CASE("quic endpoint: clients come, move, close and vanish, and each datagram goes where a "
          "walk over all connections would send it") {
  tally all;
  const auto run = [&all](sim::trial& t) { std::make_unique<world>(t, all)->live(1500); };
  CHECK(sim::search(16, run)); // 40 take over half a minute where the code is not optimized
  std::string rare;            // the numbers of the `seen` that came fewer than five times
  for (std::size_t i = 0; i < all.of.size(); ++i)
    if (all.of[i] < 5)
      rare += std::to_string(i) + ": " + std::to_string(all.of[i]) + " ";
  CHECK_EQ(rare, "");
}
