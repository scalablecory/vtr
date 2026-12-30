// What an endpoint has to do with a datagram, found the slow and plain way: by looking at every
// slot, every connection ID and every record. It keeps no state, so it cannot be out of step with
// the connections. The endpoint under test is asked the same (quic_endpoint_churn_test.cpp).
//
// It leaves open what the endpoint may choose: which free slot a client gets, which closing
// connection goes into a record, and which unvalidated handshake makes room. It says nothing of
// packets of other versions (endpoint_test.cpp has those), and it is told whose stateless reset
// a datagram is, since a connection does not show its peer's tokens.
#pragma once

#include <algorithm>
#include <span>
#include <vector>
#include <vtr/quic/endpoint.hpp>

namespace quic_test {

using namespace vtr::quic;

// What the endpoint must do.
struct expectation {
  enum class kind : std::uint8_t {
    dropped,   // nothing
    routed,    // it goes to `any_of`'s one
    record,    // a record takes it, and answers with `reply` bytes
    reset,     // it is the stateless reset of `any_of`'s one, which is draining after it
    unknown,   // a short header that nobody has: at most a stateless reset
    retry,     // a Retry
    bad_token, // nothing: its token is not good
    accepted,  // a new connection in the slot of one of `any_of`
    refused,   // CONNECTION_REFUSED
    put_off,   // nothing: handshakes that nobody proved hold the slots, all of them young
  };
  kind what = kind::dropped;
  // Where a new connection's slot comes from.
  // `unproven`: one that closed before its client proved its address, without a record.
  enum class place : std::uint8_t { free, unproven, closing, unvalidated } from{};
  std::vector<const connection*> any_of{};
  std::size_t reply = 0;
  bool may_be_silent = false; // `refused`: or no answer, and the client is to come again
};

struct plain_endpoint {
  static constexpr std::size_t config_id_length = 8; // config::local_cid_length's default
  std::span<connection* const> slots;
  std::span<const closed_connection> records;
  std::size_t retry_reserve = 0;
  std::span<const instant> since{}; // when the connection of each slot was let in
  std::span<const bool> proven{};   // whether its client ever proved an address

  // The connection that `id` names, or null.
  const connection* owner(std::span<const std::byte> id) const {
    for (const connection* c : slots)
      if (c->owns_cid(id))
        return c;
    return nullptr;
  }
  const closed_connection* record_of(std::span<const std::byte> id, instant now) const {
    for (const closed_connection& k : records)
      for (std::size_t i = 0; i < k.cid_count; ++i)
        if (now < k.until && k.cids[i] == id)
          return &k;
    return nullptr;
  }
  template <class Which>
  std::vector<const connection*> those(Which which) const {
    std::vector<const connection*> out;
    std::copy_if(slots.begin(), slots.end(), std::back_inserter(out), which);
    return out;
  }

  // For a datagram of version 1 (or a short header) from `from`. `tokens` checks a Retry token;
  // `reset_of` is the connection whose peer gave the token that the datagram ends with, or null;
  // `tls_refuses` when the factory will give no session.
  expectation expect(std::span<const std::byte> d, const path_address& from, instant now,
                     const endpoint& tokens, const connection* reset_of, bool tls_refuses) const {
    using kind = expectation::kind;
    header h;
    const header_status st = parse_header(d, config_id_length, h);
    if (st == header_status::malformed)
      return {kind::dropped};
    if (const connection* its = owner(h.dcid))
      return {.what = kind::routed, .any_of = {its}};
    if (const closed_connection* record = record_of(h.dcid, now))
      return {.what = kind::record, .reply = answer(*record, d.size(), from)};
    if (h.type == packet_type::one_rtt) {
      if (reset_of != nullptr && reset_of->peer_address() == from &&
          (reset_of->state() == conn_state::established ||
           reset_of->state() == conn_state::handshaking))
        return {.what = kind::reset, .any_of = {reset_of}};
      return {kind::unknown};
    }
    if (h.type != packet_type::initial || st != header_status::ok ||
        d.size() < min_initial_datagram || (h.token.empty() && h.dcid.size() < min_initial_dcid))
      return {kind::dropped};

    auto free = those([](const connection* c) {
      return c->state() == conn_state::idle || c->state() == conn_state::closed;
    });
    bool validated = false;
    if (h.token.empty()) {
      if (free.size() <= retry_reserve)
        return {kind::retry};
    } else {
      connection_id first;
      if (!tokens.check_token(h.token, from, h.dcid, now, first))
        return {kind::bad_token};
      validated = true;
    }
    const auto unproven = [&](instant latest) {
      std::vector<const connection*> found;
      for (std::size_t i = 0; i < slots.size(); ++i)
        if (slots[i]->state() == conn_state::handshaking && !slots[i]->address_validated() &&
            since[i] <= latest)
          found.push_back(slots[i]);
      return found;
    };
    const auto closed = [&](bool was_proven) {
      std::vector<const connection*> found;
      for (std::size_t i = 0; i < slots.size(); ++i)
        if ((slots[i]->state() == conn_state::closing ||
             slots[i]->state() == conn_state::draining) &&
            proven[i] == was_proven)
          found.push_back(slots[i]);
      return found;
    };
    auto old = unproven(now - endpoint::unproven_for), over = closed(false), closing = closed(true);
    // Who has proven its address and finds only young ones is to come again. That is so too when
    // the TLS factory gives no session: those that closed unproven end then, however many they are.
    const std::size_t all_unproven = unproven(now).size();
    const bool later = validated && old.empty() && all_unproven != 0;
    expectation out;
    // An old one ends for it too, and is told: but not one of which no packet was read, to which
    // nothing may be sent (RFC 9000 8.1). Which one ends is not looked at here.
    out.may_be_silent =
        validated && all_unproven > 1 && std::ranges::any_of(old, [](const auto* c) {
          return c->statistics().packets_received == 0;
        });
    if (!free.empty()) {
      out.any_of = std::move(free);
    } else if (!over.empty()) {
      out.from = expectation::place::unproven;
      out.any_of = std::move(over);
    } else if (!closing.empty() && std::any_of(records.begin(), records.end(),
                                               [now](const auto& k) { return now >= k.until; })) {
      out.from = expectation::place::closing;
      out.any_of = std::move(closing);
    } else if (validated && !old.empty()) {
      out.from = expectation::place::unvalidated;
      out.any_of = std::move(old);
    }
    out.what = !out.any_of.empty() && !tls_refuses ? kind::accepted
               : later                             ? kind::put_off
                                                   : kind::refused;
    return out;
  }

  // RFC 9000 10.2.1: the 1st, 2nd, 4th, ... datagram is answered, to the peer's address alone, and
  // with no more than three times the bytes that came.
  static std::size_t answer(const closed_connection& k, std::size_t size,
                            const path_address& from) {
    const bool due = k.arrived + 1 >= k.answered;
    const bool allowed = k.sent + k.size <= 3 * (k.received + size);
    return from == k.peer && due && allowed ? k.size : 0;
  }
};

} // namespace quic_test
