// What the TLS 1.3 client and server state machines share (client.hpp, server.hpp): the
// sans-I/O step interface, record input and output, the transcript, the stored secrets,
// application data, KeyUpdate and closure. Nothing here is specific to one side, so a
// server-only composition links no client code and the reverse.
//
// Input: the caller keeps received bytes in its buffer and calls receive(in, out). One call
// handles at most one record: it frames it, opens it in place, and processes what it
// holds. The step says how many bytes of `in` were consumed (drop them before the next
// call; 0 with event::none means a whole record is not there yet), how many bytes were
// written into `out` (send them), and at most one event:
//   handshake_done  the handshake completed
//   data            `data` is received application data, a view into `in` (use it before
//                   dropping the consumed bytes)
//   ticket          (client) a NewSessionTicket arrived: client::ticket()
//   peer_closed     the peer sent close_notify: it sends nothing more; later records are
//                   ignored. Our side may still send (TLS 1.3 half-close, RFC 8446 6.1)
//   peer_canceled   the peer sent user_canceled (a warning; 6.1)
//   failed          the connection failed: `error` is the alert, sent by us (written into
//                   `out` when there was room) or, with `from_peer`, received
// A record holding several handshake messages that each produce an event (tickets) is
// processed over several calls: until its last message is read, a step reports
// `consumed` 0, and the next call must pass the same bytes again (they are already
// decrypted; the record is not opened twice).
//
// Output: `out` must hold everything a step writes. A server's first flight (ServerHello,
// change_cipher_spec, the encrypted flight with the certificate chain and signature) is
// the largest: about 400 bytes plus the chain; `max_record * 2` holds a chain of 16 KiB.
// A step that runs out of room fails with internal_error.
//
// Errors (RFC 8446 6): every check names the alert it sends; after `failed` every call
// returns `failed` again and writes nothing. Alerts other than close_notify and
// user_canceled are fatal whatever their level (6.2). Application data before the
// handshake has keyed it, handshake messages out of order, and a message that does not
// end at a key change (5.1) are unexpected_message.
//
// Sending: write() seals application data into records (2^14 bytes each), first sending a
// KeyUpdate when the key has sealed half its record limit (record_protection's
// key_update_due(), RFC 8446 5.5); update_key() sends one on request; a received
// KeyUpdate with update_requested is answered with one before anything else is sent
// (4.6.3). close() sends close_notify. These return internal_error, without failing the
// connection, when the call is not allowed (before the handshake, after close()).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/tls/alert.hpp>
#include <vtr/tls/handshake.hpp>
#include <vtr/tls/key_schedule.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls/suites.hpp>

namespace vtr::tls {

// A wall clock: milliseconds since the Unix epoch (UTC). Tickets age by it and
// certificates are validated at its time.
template <class C>
concept wall_clock = requires(C& c) {
  { c.unix_ms() } -> std::convertible_to<std::uint64_t>;
};

class clock_ref {
public:
  template <wall_clock C>
    requires(!std::same_as<std::remove_cv_t<C>, clock_ref>)
  explicit clock_ref(C& c) noexcept
      : ctx_(&c), fn_([](void* p) noexcept -> std::uint64_t {
          return static_cast<std::uint64_t>(static_cast<C*>(p)->unix_ms());
        }) {}
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return fn_(ctx_); }

private:
  void* ctx_;
  std::uint64_t (*fn_)(void*) noexcept;
};

// A server's certificates (DER, leaf first), as sent and received.
using certificate_chain = std::span<const std::span<const std::byte>>;

enum class event : std::uint8_t {
  none,
  handshake_done,
  data,
  ticket,
  peer_closed,
  peer_canceled,
  failed,
};

struct step {
  std::size_t consumed = 0;
  std::size_t written = 0;
  event what = event::none;
  // event::data: the application data; event::ticket (client): the ticket's bytes. A view
  // of the caller's input (or the reassembly storage), valid until the next call.
  std::span<const std::byte> data;
  alert error = alert::close_notify; // event::failed
  bool from_peer = false;            // event::failed: the alert was the peer's
};

struct write_step {
  std::size_t consumed = 0; // bytes of the data sealed
  std::size_t written = 0;  // bytes of records written into `out`
};

// What a connection counts (a refusal that is not an error has a counter).
struct connection_stats {
  std::uint64_t records_received = 0;
  std::uint64_t records_dropped = 0; // compatibility change_cipher_spec, skipped early data
  std::uint64_t key_updates_sent = 0;
  std::uint64_t key_updates_received = 0;
};

// The size of a signature scheme's CertificateVerify input: 64 spaces, the context
// string, a zero byte, the transcript hash (RFC 8446 4.4.3).
inline constexpr std::string_view server_signature_context = "TLS 1.3, server CertificateVerify";
inline constexpr std::size_t max_signed_content = 64 + 33 + 1 + 64;

// Builds the content a server's CertificateVerify signs; its size.
inline std::size_t certificate_verify_content(std::span<const std::byte> transcript_hash,
                                              std::span<std::byte, max_signed_content> out) noexcept {
  std::size_t n = 0;
  for (; n < 64; ++n)
    out[n] = std::byte{0x20};
  for (const char c : server_signature_context)
    out[n++] = static_cast<std::byte>(c);
  out[n++] = std::byte{0};
  std::memcpy(out.data() + n, transcript_hash.data(), transcript_hash.size());
  return n + transcript_hash.size();
}

// Tests only: a provider may define
//   static std::span<const std::byte> rewrite_outgoing(handshake_type, std::span<const std::byte>)
// to replace a handshake message a state machine wrote with other bytes before it is
// hashed and sent. The RFC 8448 trace tests use it to send the traces' ClientHello and
// EncryptedExtensions, which carry extensions vtr does not implement. A provider without
// it compiles no trace of the hook.
template <class P>
concept rewrites_outgoing = requires(handshake_type t, std::span<const std::byte> m) {
  { P::rewrite_outgoing(t, m) } -> std::same_as<std::span<const std::byte>>;
};

namespace detail {

template <class... T>
struct type_list {};

template <class L, class T>
struct push_unique;
template <class... Ts, class T>
struct push_unique<type_list<Ts...>, T> {
  using type = std::conditional_t<(std::is_same_v<Ts, T> || ...), type_list<Ts...>,
                                  type_list<Ts..., T>>;
};
template <class L, class... S>
struct fold_hashes {
  using type = L;
};
template <class L, class S0, class... S>
struct fold_hashes<L, S0, S...>
    : fold_hashes<typename push_unique<L, typename S0::hash>::type, S...> {};

template <class L>
struct transcripts_of;
template <class... H>
struct transcripts_of<type_list<H...>> {
  using type = std::tuple<transcript<H>...>;
};
// One running transcript per distinct hash of the suites: a client hashes its
// ClientHello before it knows which suite the server picks.
template <class... S>
using transcript_set = typename transcripts_of<typename fold_hashes<type_list<>, S...>::type>::type;

template <class... S>
using protection_of = std::variant<std::monostate, record_protection<S>...>;

// Calls f(alternative) for the variant's active alternative other than monostate (index
// 0). No std::visit: nothing to throw.
template <class V, class F>
bool visit_active(V& v, F&& f) {
  return [&]<std::size_t... I>(std::index_sequence<I...>) {
    return ((v.index() == I + 1 ? (f(*std::get_if<I + 1>(&v)), true) : false) || ...);
  }(std::make_index_sequence<std::variant_size_v<V> - 1>{});
}

inline constexpr std::byte change_cipher_spec_record[6] = {std::byte{20}, std::byte{3},
                                                           std::byte{3},  std::byte{0},
                                                           std::byte{1},  std::byte{1}};

// The record and handshake machinery; Derived (the client or the server) implements
//   result<bool> on_handshake_message(const handshake_message&, step&)  (true: a key
//       change follows the message, so it must end its record, 5.1)
//   result<void> on_post_handshake(const handshake_message&, step&)  (after the handshake,
//       anything but KeyUpdate)
template <tls_provider P, class Derived>
class core {
public:
  using provider_type = P;
  using suites = typename P::suites;
  static constexpr std::size_t digest_max = suites::max_digest;
  using stored_secret = secret_bytes<digest_max>;

  // The handshake is complete and application data may flow.
  [[nodiscard]] bool connected() const noexcept { return phase_ == phase::connected; }
  [[nodiscard]] bool failed() const noexcept { return phase_ == phase::failed; }
  // The negotiated cipher suite (0 before the server's choice is known).
  [[nodiscard]] std::uint16_t cipher_suite() const noexcept { return suite_fixed_ ? suite_ : 0; }
  [[nodiscard]] const connection_stats& stats() const noexcept { return stats_; }
  [[nodiscard]] bool write_closed() const noexcept { return write_closed_; }
  [[nodiscard]] bool read_closed() const noexcept { return read_closed_; }

  // Handles at most one record of `in`; see the file comment.
  [[nodiscard]] step receive(std::span<std::byte> in, std::span<std::byte> out) noexcept {
    begin_output(out);
    step s;
    if (phase_ == phase::failed) {
      s.what = event::failed;
      s.error = failure_;
      s.from_peer = failure_from_peer_;
      return s;
    }
    if (pending_record_ != 0) {
      if (auto r = drain(s); !r)
        return fail(s, r.error());
      if (!reader_.record_pending()) {
        s.consumed = pending_record_;
        pending_record_ = 0;
      }
      return finish(s);
    }
    auto f = frame_record(in);
    if (!f)
      return fail(s, f.error());
    if (f->size == 0)
      return s;
    const auto rec = in.first(f->size);
    s.consumed = f->size;
    ++stats_.records_received;
    if (read_closed_)
      return s; // 6.1: data after a closure alert is ignored
    auto opened = open_record(rec);
    if (!opened)
      return fail(s, opened.error());
    if (opened->dropped) {
      ++stats_.records_dropped;
      return finish(s);
    }
    switch (opened->type) {
    case content_type::alert:
      return on_alert(s, opened->content);
    case content_type::handshake:
      if (auto p = reader_.push(opened->content); !p)
        return fail(s, p.error());
      if (auto r = drain(s); !r)
        return fail(s, r.error());
      if (reader_.record_pending()) {
        pending_record_ = f->size;
        s.consumed = 0;
      }
      return finish(s);
    case content_type::application_data:
      if (!app_read_)
        return fail(s, alert::unexpected_message);
      if (auto b = reader_.check_boundary(); !b)
        return fail(s, b.error());
      if (!opened->content.empty()) {
        s.what = event::data;
        s.data = opened->content;
      }
      return finish(s);
    default:
      return fail(s, alert::unexpected_message);
    }
  }

  // Seals application data into records in `out`: as much of `data` as fits, in records
  // of at most 2^14 bytes, preceded by a KeyUpdate when the key is due (5.5).
  // internal_error before the handshake completes, after close() or after a failure.
  [[nodiscard]] result<write_step> write(std::span<const std::byte> data,
                                         std::span<std::byte> out) noexcept {
    if (phase_ != phase::connected || write_closed_)
      return std::unexpected(alert::internal_error);
    begin_output(out);
    write_step w;
    constexpr std::size_t overhead = record_header_size + 1 + 16;
    while (w.consumed < data.size()) {
      if (write_key_due()) {
        if (auto r = send_key_update(key_update_request::update_not_requested); !r)
          break; // no room for it: the caller sends what was written and calls again
      }
      const std::size_t room = out_.size() - pos_;
      if (room <= overhead)
        break;
      const std::size_t n = std::min({max_plaintext, data.size() - w.consumed, room - overhead});
      result<std::size_t> sealed = std::unexpected(alert::internal_error);
      visit_active(write_, [&](auto& p) {
        sealed = p.seal(content_type::application_data, data.subspan(w.consumed, n), 0,
                        out_.subspan(pos_));
      });
      if (!sealed)
        break;
      pos_ += *sealed;
      w.consumed += n;
    }
    w.written = pos_;
    return w;
  }

  // Sends a KeyUpdate (4.6.3) and moves to the next sending key; `ask_peer` sets
  // update_requested. Its size in `out`.
  [[nodiscard]] result<std::size_t> update_key(bool ask_peer, std::span<std::byte> out) noexcept {
    if (phase_ != phase::connected || write_closed_)
      return std::unexpected(alert::internal_error);
    begin_output(out);
    if (auto r = send_key_update(ask_peer ? key_update_request::update_requested
                                          : key_update_request::update_not_requested);
        !r)
      return std::unexpected(r.error());
    return pos_;
  }

  // Sends close_notify (6.1): nothing more will be sent. Its size in `out`.
  [[nodiscard]] result<std::size_t> close(std::span<std::byte> out) noexcept {
    if (phase_ == phase::failed || write_closed_)
      return std::unexpected(alert::internal_error);
    begin_output(out);
    if (auto r = write_alert(alert::close_notify); !r)
      return std::unexpected(r.error());
    write_closed_ = true;
    return pos_;
  }

protected:
  enum class phase : std::uint8_t { handshake, connected, failed };

  core(std::span<std::byte> storage, crypto::cpu_features cpu) noexcept
      : reader_(storage), cpu_(cpu) {}

  Derived& self() noexcept { return static_cast<Derived&>(*this); }

  // --- Output ------------------------------------------------------------------------

  void begin_output(std::span<std::byte> out) noexcept {
    out_ = out;
    pos_ = 0;
    open_ = open_kind::none;
  }

  [[nodiscard]] bool writing_protected() const noexcept { return write_.index() != 0; }

  // Seals or frames the open handshake record.
  result<void> close_record() noexcept {
    if (open_ == open_kind::none)
      return {};
    const auto kind = open_;
    open_ = open_kind::none;
    if (kind == open_kind::plain) {
      const std::uint16_t v = plain_version_;
      out_[rec_] = static_cast<std::byte>(content_type::handshake);
      out_[rec_ + 1] = static_cast<std::byte>(v >> 8);
      out_[rec_ + 2] = static_cast<std::byte>(v);
      out_[rec_ + 3] = static_cast<std::byte>(len_ >> 8);
      out_[rec_ + 4] = static_cast<std::byte>(len_);
      pos_ = rec_ + record_header_size + len_;
      return {};
    }
    result<std::size_t> sealed = std::unexpected(alert::internal_error);
    visit_active(write_, [&](auto& p) {
      sealed = p.seal(content_type::handshake, out_.subspan(rec_ + record_header_size, len_), 0,
                      out_.subspan(rec_));
    });
    if (!sealed)
      return std::unexpected(sealed.error());
    pos_ = rec_ + *sealed;
    return {};
  }

  // A compatibility change_cipher_spec record (RFC 8446 D.4).
  result<void> write_change_cipher_spec() noexcept {
    if (auto r = close_record(); !r)
      return r;
    if (out_.size() - pos_ < sizeof change_cipher_spec_record)
      return std::unexpected(alert::internal_error);
    std::memcpy(out_.data() + pos_, change_cipher_spec_record, sizeof change_cipher_spec_record);
    pos_ += sizeof change_cipher_spec_record;
    ccs_pending_ = false;
    return {};
  }

  // Before the first protected record of a client in compatibility mode.
  result<void> before_protected() noexcept {
    if (ccs_pending_)
      return write_change_cipher_spec();
    return {};
  }

  result<void> write_alert(alert a) noexcept {
    if (auto r = close_record(); !r)
      return r;
    const std::byte body[2] = {static_cast<std::byte>(level_of(a)), static_cast<std::byte>(a)};
    if (!writing_protected()) {
      auto n = write_plaintext_record(content_type::alert, body, out_.subspan(pos_));
      if (!n)
        return std::unexpected(n.error());
      pos_ += *n;
      return {};
    }
    if (auto r = before_protected(); !r)
      return r;
    result<std::size_t> sealed = std::unexpected(alert::internal_error);
    visit_active(write_,
                 [&](auto& p) { sealed = p.seal(content_type::alert, body, 0, out_.subspan(pos_)); });
    if (!sealed)
      return std::unexpected(sealed.error());
    pos_ += *sealed;
    return {};
  }

  // Writes one handshake message: body(writer&) writes its body; patch(msg) may change
  // its bytes (a PSK binder); after(msg) sees the bytes that are sent (hash them there).
  // Messages are appended to the open record of the same protection, which is split at
  // 2^14 bytes.
  template <class Body, class Patch, class After>
  result<void> emit(handshake_type type, Body&& body, Patch&& patch, After&& after) noexcept {
    const bool prot = writing_protected();
    const open_kind kind = prot ? open_kind::protected_ : open_kind::plain;
    if (open_ != kind) {
      if (auto r = close_record(); !r)
        return r;
      if (prot)
        if (auto r = before_protected(); !r)
          return r;
      rec_ = pos_;
      len_ = 0;
      if (out_.size() - pos_ < record_header_size)
        return std::unexpected(alert::internal_error);
      open_ = kind;
    }
    const std::size_t reserve = prot ? 1 + 16 : 0;
    const std::size_t at = rec_ + record_header_size + len_;
    if (out_.size() < at + reserve)
      return std::unexpected(alert::internal_error);
    writer w(out_.subspan(at, out_.size() - at - reserve));
    const auto m = begin_message(w, type);
    body(w);
    end_message(w, m);
    if (!w.ok())
      return std::unexpected(alert::internal_error);
    std::span<std::byte> msg = out_.subspan(at, w.size());
    patch(msg);
    if constexpr (rewrites_outgoing<P>) {
      const auto alt = P::rewrite_outgoing(type, msg);
      if (alt.data() != msg.data()) {
        if (alt.size() > out_.size() - at - reserve)
          return std::unexpected(alert::internal_error);
        std::memmove(out_.data() + at, alt.data(), alt.size());
        msg = out_.subspan(at, alt.size());
      }
    }
    after(std::span<const std::byte>(msg));
    len_ += msg.size();
    // Split at 2^14 bytes of content: move the rest past the next record's header (and
    // this record's type byte and tag), close this record, open the next.
    while (len_ > max_plaintext) {
      const std::size_t over = len_ - max_plaintext;
      const std::size_t shift = record_header_size + reserve;
      const std::size_t src = rec_ + record_header_size + max_plaintext;
      if (out_.size() < src + shift + over + reserve)
        return std::unexpected(alert::internal_error);
      std::memmove(out_.data() + src + shift, out_.data() + src, over);
      len_ = max_plaintext;
      if (auto r = close_record(); !r)
        return r;
      rec_ = pos_;
      len_ = over;
      open_ = kind;
    }
    return {};
  }

  template <class Body>
  result<void> emit_hashed(handshake_type type, Body&& body) noexcept {
    return emit(type, body, [](std::span<std::byte>) {},
                [this](std::span<const std::byte> m) { hash_message(m); });
  }

  // KeyUpdate (not in the transcript), then the next sending key.
  result<void> send_key_update(key_update_request r) noexcept {
    if (auto e = emit(
            handshake_type::key_update, [&](writer& w) { w.u8(static_cast<std::uint8_t>(r)); },
            [](std::span<std::byte>) {}, [](std::span<const std::byte>) {});
        !e)
      return e;
    if (auto e = close_record(); !e)
      return e;
    visit_active(write_, [](auto& p) { p.update_key(); });
    ++stats_.key_updates_sent;
    return {};
  }

  [[nodiscard]] bool write_key_due() const noexcept {
    bool due = false;
    visit_active(write_, [&](const auto& p) { due = p.key_update_due(); });
    return due;
  }

  step finish(step& s) noexcept {
    if (auto r = close_record(); !r)
      return fail(s, r.error());
    s.written = pos_;
    return s;
  }

  // Ends the connection with `a`: what this call wrote so far is kept (its open record
  // sealed when it can be), then the alert when there is room.
  step fail(step& s, alert a) noexcept {
    if (auto r = close_record(); !r)
      pos_ = rec_; // drop the record that could not be sealed
    (void)write_alert(a);
    phase_ = phase::failed;
    failure_ = a;
    s.what = event::failed;
    s.error = a;
    s.data = {};
    s.written = pos_;
    return s;
  }

  step on_alert(step& s, std::span<const std::byte> body) noexcept {
    if (auto b = reader_.check_boundary(); !b)
      return fail(s, b.error());
    // The level is not consulted: RFC 8446 6 makes every alert but these two an error.
    const auto a = static_cast<alert>(body[1]);
    if (a == alert::close_notify) {
      read_closed_ = true;
      s.what = event::peer_closed;
      return finish(s);
    }
    if (a == alert::user_canceled) {
      s.what = event::peer_canceled;
      return finish(s);
    }
    phase_ = phase::failed;
    failure_ = a;
    failure_from_peer_ = true;
    s.what = event::failed;
    s.error = a;
    s.from_peer = true;
    s.written = pos_;
    return s;
  }

  // --- Input -------------------------------------------------------------------------

  result<record> open_record(std::span<std::byte> rec) noexcept {
    if (read_.index() == 0)
      return open_plaintext(rec, rules_);
    result<record> r = std::unexpected(alert::internal_error);
    visit_active(read_, [&](auto& p) { r = p.open(rec, rules_); });
    return r;
  }

  // Reads messages from the reader until it needs another record, an event is produced,
  // or an error.
  result<void> drain(step& s) noexcept {
    for (;;) {
      auto m = reader_.next();
      if (!m)
        return std::unexpected(m.error());
      if (!*m)
        return {};
      const handshake_message& msg = **m;
      if (phase_ == phase::connected) {
        if (msg.type == handshake_type::key_update) {
          if (auto r = on_key_update(msg); !r)
            return r;
          if (auto b = reader_.check_boundary(); !b)
            return b;
          continue;
        }
        if (auto r = self().on_post_handshake(msg, s); !r)
          return r;
      } else {
        auto key_change = self().on_handshake_message(msg, s);
        if (!key_change)
          return std::unexpected(key_change.error());
        if (*key_change)
          if (auto b = reader_.check_boundary(); !b)
            return b;
      }
      if (s.what != event::none)
        return {};
    }
  }

  result<void> on_key_update(const handshake_message& m) noexcept {
    auto ku = parse_key_update(m.body);
    if (!ku)
      return std::unexpected(ku.error());
    visit_active(read_, [](auto& p) { p.update_key(); });
    ++stats_.key_updates_received;
    // 4.6.3: answer a request before sending anything else, unless we have closed.
    if (ku->request == key_update_request::update_requested && !write_closed_)
      return send_key_update(key_update_request::update_not_requested);
    return {};
  }

  // --- Transcript and secrets ----------------------------------------------------------

  template <class H>
  transcript<H>& transcript_for() noexcept {
    return std::get<transcript<H>>(transcripts_);
  }

  // Adds a message to the transcript: to every hash's until the suite is fixed.
  void hash_message(std::span<const std::byte> m) noexcept {
    if (suite_fixed_) {
      suites::visit(suite_, [&](auto s) {
        transcript_for<typename decltype(s)::hash>().update(m);
      });
      return;
    }
    std::apply([&](auto&... t) { (t.update(m), ...); }, transcripts_);
  }

  template <std::size_t N>
  static void store(stored_secret& to, std::span<const std::byte, N> from) noexcept {
    static_assert(N <= digest_max);
    to = stored_secret{};
    std::memcpy(to.data().data(), from.data(), N);
  }
  template <class H>
  static std::span<const std::byte, H::digest_size> get(const stored_secret& s) noexcept {
    return s.view().template first<H::digest_size>();
  }

  // The handshake and master secrets from the PSK (empty: none) and the (EC)DHE secret,
  // with the transcript through the ServerHello.
  template <class S>
  void derive_handshake_secrets(std::span<const std::byte> psk,
                                std::span<const std::byte> shared) noexcept {
    using H = typename S::hash;
    const early_secret<H> early(psk);
    const auto hs = early.handshake(shared);
    const auto th = transcript_for<H>().current();
    store(c_hs_, hs.client_handshake_traffic_secret(th).view());
    store(s_hs_, hs.server_handshake_traffic_secret(th).view());
    store(master_, hs.master().view());
  }

  template <class S>
  void set_read_key(std::span<const std::byte, S::hash::digest_size> secret_in) noexcept {
    read_.template emplace<record_protection<S>>(secret_in, cpu_);
  }
  template <class S>
  result<void> set_write_key(std::span<const std::byte, S::hash::digest_size> secret_in) noexcept {
    if (auto r = close_record(); !r)
      return r;
    write_.template emplace<record_protection<S>>(secret_in, cpu_);
    return {};
  }

  // Finished.verify_data for our side (base: our handshake traffic secret) over the
  // transcript as it stands.
  template <class S>
  crypto::digest_of<typename S::hash> finished_value(const stored_secret& base) noexcept {
    using H = typename S::hash;
    const auto key = finished_key<H>(get<H>(base));
    return verify_data<H>(key.view(), transcript_for<H>().current());
  }
  template <class S>
  bool check_finished(const stored_secret& base, std::span<const std::byte> received) noexcept {
    using H = typename S::hash;
    const auto key = finished_key<H>(get<H>(base));
    return check_verify_data<H>(key.view(), transcript_for<H>().current(), received);
  }

  using protection = typename suites::template apply<protection_of>;
  using transcripts = typename suites::template apply<transcript_set>;

  enum class open_kind : std::uint8_t { none, plain, protected_ };

  handshake_reader reader_;
  crypto::cpu_features cpu_;
  receive_rules rules_;
  protection read_;
  protection write_;
  transcripts transcripts_{};
  stored_secret c_hs_, s_hs_, master_, res_master_;
  connection_stats stats_;

  std::span<std::byte> out_;
  std::size_t pos_ = 0;
  std::size_t rec_ = 0;
  std::size_t len_ = 0;
  std::size_t pending_record_ = 0;
  std::uint16_t suite_ = 0;
  std::uint16_t plain_version_ = legacy_record_version;
  open_kind open_ = open_kind::none;
  phase phase_ = phase::handshake;
  alert failure_ = alert::close_notify;
  bool failure_from_peer_ = false;
  bool suite_fixed_ = false;
  bool app_read_ = false;
  bool ccs_pending_ = false;
  bool read_closed_ = false;
  bool write_closed_ = false;
};

} // namespace detail
} // namespace vtr::tls
