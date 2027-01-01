// The connections of a server with web::h3: a place for each, which is memory taken when clients
// come and given back when many have gone, and who gets one. As many as there is memory for, or
// web::limits::connections together with those over TCP.
//
// Who is counted under that limit, and who gives way:
//
//   | a connection                       | counts | gives way                                |
//   |------------------------------------|--------|------------------------------------------|
//   | whose client proved its address    | yes    | to nobody                                |
//   | that closed before such a proof    | yes    | at the limit, first of all and at once   |
//   | in a handshake that proved nothing | yes    | at the limit: to a client over TCP, and  |
//   |                                    |        | after endpoint::unproven_for to one over |
//   |                                    |        | QUIC that has proven its address. Its    |
//   |                                    |        | client is told (CONNECTION_REFUSED)      |
//   | proven, in its closing period      | no     | it ends by itself; those beyond as many  |
//   |                                    |        | as the limit count                       |
//
// On several cores the limit counts what clients of all cores have proven, and those over TCP. The
// handshakes that proved nothing are beside it, each core's its own, and get in while there is
// room for them too; who proves its address when another core has taken the last place is refused
// then (CONNECTION_REFUSED). When other cores take places, those here are more than there is room
// for: as many as that takes give way to the next client who has proven its address, and none
// when all of them would not be enough. One datagram answers that client's, so the last of them
// is told, and the others find out as one does whose CONNECTION_CLOSE is lost.
//
// So datagrams with forged addresses keep nobody out, over TCP or QUIC. With most_unproven
// connections that proved nothing, closed or not, each new client is asked to prove its address
// first (Retry), so they take no more memory than that many places.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vtr/buffer/lease.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/quic/connection.hpp>
#include <vtr/quic/connection_memory.hpp>
#include <vtr/quic/endpoint.hpp>
#include <vtr/quic/tls_adapter.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/web/detail/many_cores.hpp>
#include <vtr/web/detail/own_identity.hpp>
#include <vtr/web/detail/serving.hpp>

namespace vtr::web::detail {

class quic_places {
public:
  // What the peer may open: requests, and its control stream, QPACK's two and one to spare; ours
  // are those three.
  static constexpr unsigned most_requests = 100; // RFC 9114 6.1: no fewer
  static constexpr unsigned one_way = 4, ours = 3;
  using session = quic::tls_server_session<tls::default_provider, own_identity::signer, 4096,
                                           16384>; // a chain of web::from_files, whole
  // Handshakes at the same time that proved nothing, before each client has to.
  static constexpr std::size_t most_unproven = 256;
  // Free places are added so many at a time, before the last ones are taken: when there is no
  // memory for a moment, the clients of that moment still find some.
  static constexpr std::size_t at_a_time = 8, few = 4;
  // Free places that stay, beside a quarter of those in use; the others go back as clients come.
  static constexpr std::size_t kept_free = 32;

  // What lies behind each place for its connection's search for larger datagrams. By this alone it
  // is made, so a server that searches for none links nothing of it.
  struct behind {
    std::uint32_t size;
    quic::larger_datagrams* (*make)(void* at) noexcept;
  };

  // `most`: web::limits::connections. All arguments but that outlive it. Throws: out_of_space, when
  // there is not even memory for one place. `of_all`, for a server on every core: `most` is of all
  // its cores together, and `may_go_on` and `turned` hear of each turn. `larger` null: no search.
  quic_places(const session::config& tls, quic::connection_pools& pools, const serving& all,
              unsigned most, server_of_all* of_all = nullptr, const behind* larger = nullptr);
  quic_places(const quic_places&) = delete;
  quic_places& operator=(const quic_places&) = delete;
  // After the endpoint.
  ~quic_places();

  // For the endpoint, which `serves` names before its first datagram.
  [[nodiscard]] std::span<quic::connection* const> slots() const noexcept {
    return {table_.connections, used_};
  }
  [[nodiscard]] quic::tls_factory factory() noexcept { return {this, &make, &done, &make_room}; }
  void serves(quic::endpoint& ep) noexcept { ep_ = &ep; }

  // Its connections that count (this header's comment).
  [[nodiscard]] std::size_t open() const noexcept;
  // Those of open() that give way, and quic::endpoint's end of one of them.
  [[nodiscard]] std::size_t unproven() const noexcept {
    return ep_ == nullptr ? 0 : ep_->unproven();
  }
  quic::gave_way drop_unproven(time::instant now, std::span<std::byte> farewell) noexcept {
    return ep_->drop_unproven(now, farewell);
  }
  // As http3::server's watch, where cores share the limit. Before a turn of one of them: one that
  // has proven its address has a place among those of all from now on, or is refused, before a
  // request of its client reaches a handler: that client asks again elsewhere. After the turn: one
  // that has closed gives its place back.
  [[nodiscard]] bool may_go_on(const quic::connection& its) noexcept;
  void turned(const quic::connection& its) noexcept;
  // How many connections there were when a client was refused since there was no memory for one
  // more, at the time when they were most; else 0.
  [[nodiscard]] std::size_t short_at() const noexcept;

private:
  using storage = quic::lean_connection_storage<most_requests + one_way + ours, 64>;
  struct place {
    place(quic::connection_pools& pools, lease in, quic::larger_datagrams* larger) noexcept
        : conn(with(kept.memory(pools), larger)), room(static_cast<lease&&>(in)) {}
    static quic::connection_memory with(quic::connection_memory of,
                                        quic::larger_datagrams* larger) noexcept {
      of.larger = larger;
      return of;
    }
    storage kept;
    quic::connection conn;
    lease tls;           // its session, while the handshake lasts
    lease room;          // this object's own memory
    bool counts = false; // it has one of of_all_'s places
  };
  // By number: the places, null where there is none, and the numbers under used_ that have none.
  struct table {
    quic::connection** connections = nullptr;
    place** places = nullptr;
    std::uint32_t* holes = nullptr;
    std::size_t room = 0;
  };

  // For the endpoint: a session for the connection at `index`, which is free until then. Null: the
  // limit is reached or there is no memory.
  static quic::tls_session* make(void* self, std::size_t index) noexcept;
  static void done(void* self, std::size_t index) noexcept;
  static std::optional<quic::gave_way> make_room(void* self, quic::endpoint& ep, time::instant now,
                                                 std::span<std::byte> farewell) noexcept;
  // How many of the unproven() have to end before the limit lets one more in.
  [[nodiscard]] std::size_t too_many() const noexcept;
  bool enlarge_table() noexcept;
  static void give(const table& old) noexcept;
  bool add_place() noexcept;
  static void end(place& one) noexcept;
  // What a new one is held against most_ with.
  [[nodiscard]] std::uint64_t with_others() const noexcept;
  void leaves(place& one) noexcept; // gives its place among those of all back
  // One client more is about to have a place: the free ones that it leaves are enough and not many.
  // False when it would have the last one, since there is no memory. That one is given to
  // nobody: without a free slot the endpoint asks for no session, and nothing here would run and
  // find that there is memory again.
  bool adjust() noexcept;

  const session::config* tls_;
  quic::connection_pools* pools_;
  const serving* all_;
  unsigned most_;
  server_of_all* of_all_;
  const behind* larger_;
  paged_buffer_pool<> rooms_, sessions_;
  table table_;
  std::size_t used_ = 0, holes_ = 0;
  quic::endpoint* ep_ = nullptr;
  std::size_t peak_ = 0;
  std::size_t short_ = 0; // connections when there was no memory here for one more, the most
  bool was_full_ = false; // a client came at the limit
};

} // namespace vtr::web::detail
