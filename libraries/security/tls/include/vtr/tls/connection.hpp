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
//   ticket          (client) a NewSessionTicket arrived: `data` is the ticket's bytes (as
//                   application data, valid until the bytes are dropped), client::ticket()
//                   the session
//   peer_closed     the peer sent close_notify: it sends nothing more; later records are
//                   ignored. Our side may still send (TLS 1.3 half-close, RFC 8446 6.1).
//                   Before handshake_done it means the handshake will never complete
//                   (connected() stays false): the caller ends it as a failure, as
//                   tls::stream's handshake() does (connection_reset). It is not `failed`:
//                   close_notify is not an error alert, and none is sent back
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
// end at a key change (5.1) are unexpected_message, and so is a record past
// `max_idle_records` in a row that carry nothing (empty application data, user_canceled,
// change_cipher_spec).
//
// Sending: write() seals application data into records (2^14 bytes each), first sending a
// KeyUpdate when the key has sealed half its record limit (record_protection's
// key_update_due(), RFC 8446 5.5); update_key() sends one on request; a received
// KeyUpdate with update_requested is answered with one before anything else is sent
// (4.6.3), once for all the requests between two writes of data, and not after close().
// close() sends close_notify. These return internal_error, without failing the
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
#include <vtr/tls/quic.hpp>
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

// The context string a server's CertificateVerify signs (RFC 8446 4.4.3); 33 bytes.
inline constexpr std::string_view server_signature_context = "TLS 1.3, server CertificateVerify";
// The largest CertificateVerify input: 64 spaces, the context string (33), a zero byte,
// the transcript hash (at most 64 bytes).
inline constexpr std::size_t max_signed_content = 64 + 33 + 1 + 64;

// Builds the content a server's CertificateVerify signs; its size.
inline std::size_t
certificate_verify_content(std::span<const std::byte> transcript_hash,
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
  using type =
      std::conditional_t<(std::is_same_v<Ts, T> || ...), type_list<Ts...>, type_list<Ts..., T>>;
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

// What a session is bound to (RFC 8446 4.6.1, 4.2.11): Hash(u8 length || the server name
// in lower case || u8 length || the ALPN protocol). The client binds to the name alone
// (ALPN empty); the server to both. Names and protocols are at most 255 bytes on the wire.
template <crypto::hash H>
crypto::digest_of<H> session_binding(std::string_view name, std::string_view alpn) noexcept {
  std::byte buf[2 + 255 + 255];
  std::size_t n = 0;
  const std::size_t nl = std::min<std::size_t>(name.size(), 255);
  buf[n++] = static_cast<std::byte>(nl);
  for (std::size_t i = 0; i < nl; ++i) {
    const char c = name[i];
    buf[n++] = static_cast<std::byte>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
  }
  const std::size_t al = std::min<std::size_t>(alpn.size(), 255);
  buf[n++] = static_cast<std::byte>(al);
  for (std::size_t i = 0; i < al; ++i)
    buf[n++] = static_cast<std::byte>(alpn[i]);
  H h;
  h.update(std::span<const std::byte>(buf, n));
  return h.finish();
}

// The most records in a row that carry nothing (an empty application_data record, a
// user_canceled alert, a compatibility change_cipher_spec) a peer may send; one more is
// unexpected_message. OpenSSL allows 32 empty records.
inline constexpr std::uint8_t max_idle_records = 32;

inline constexpr std::byte change_cipher_spec_record[6] = {
    std::byte{20}, std::byte{3}, std::byte{3}, std::byte{0}, std::byte{1}, std::byte{1}};

// The record and handshake machinery; Derived (the client or the server) implements
//   result<bool> on_handshake_message(const handshake_message&, step&)  (true: a key
//       change follows the message, so it must end its record, 5.1)
//   result<void> on_post_handshake(const handshake_message&, step&)  (after the handshake,
//       anything but KeyUpdate)
// Derived also writes these protected fields directly, each at one step of its handshake:
// suite_ and suite_fixed_ (the chosen suite), phase_ (connected, failed), rules_ (what a
// record may be at that point), app_read_, plain_version_ and ccs_pending_ (client),
// c_hs_, s_hs_, master_ and res_master_ (through store), quic_ (its levels) and limit_.
// The field comments below say what each holds.
template <tls_provider P, class Derived>
class core {
  static_assert(!(is_quic<P> && record_size_limit_of<P> != 0),
                "RFC 8449's record_size_limit is about records, which QUIC does not have");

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

  // Keying material (RFC 8446 7.5), for a provider with `exporter`: TLS-Exporter(label,
  // context, out.size()) from the exporter master secret. internal_error before the
  // handshake completes, after a failure, for a label longer than max_label or more than
  // 255 hash lengths of output.
  [[nodiscard]] result<void> export_keying_material(std::string_view label,
                                                    std::span<const std::byte> context,
                                                    std::span<std::byte> out) const noexcept
    requires has_exporter<P>
  {
    if (phase_ != phase::connected)
      return std::unexpected(alert::internal_error);
    bool ok = false;
    suites::visit(suite_, [&](auto s) {
      using H = typename decltype(s)::hash;
      ok = tls_exporter<H>(get<H>(exp_master_), label, context, out);
    });
    if (!ok)
      return std::unexpected(alert::internal_error);
    return {};
  }

  // RFC 8449, for a provider with `record_size_limit`: the limit the peer advertised (the
  // largest TLSInnerPlaintext we send it), or 0 when it advertised none.
  [[nodiscard]] std::uint16_t peer_record_size_limit() const noexcept
    requires(record_size_limit_of<P> != 0)
  {
    return limit_.peer;
  }

  // --- QUIC (with_quic<P>, quic.hpp) ---------------------------------------------------

  // The handler and our transport parameters (the quic_transport_parameters body), before
  // start() or the first provide(); both must outlive the handshake.
  void set_quic(quic_handler& h, std::span<const std::byte> transport_parameters) noexcept
    requires is_quic<P>
  {
    quic_.handler = &h;
    quic_.local_params = transport_parameters;
  }

  // Handshake bytes received at `level`, in order (the CRYPTO stream of that level). What
  // TLS sends in answer, its secrets and the peer's transport parameters go to the
  // handler. `scratch` holds the largest message we write (a server's Certificate). The
  // error is the alert (CRYPTO_ERROR 0x100 + alert), or PROTOCOL_VIOLATION when
  // protocol_violation() says so; after one, every call fails again.
  [[nodiscard]] result<void> provide(quic_level level, std::span<const std::byte> data,
                                     std::span<std::byte> scratch) noexcept
    requires is_quic<P>
  {
    begin_output(scratch);
    if (phase_ == phase::failed)
      return std::unexpected(failure_);
    step s;
    if (quic_.handler == nullptr)
      return quit(s, alert::internal_error);
    // 4.1.3: TLS reads one level at a time. Bytes at an earlier level extend a flow that
    // already ended; QUIC cannot open a later one before TLS gives it the keys.
    if (level != quic_.read) {
      quic_.violation = level < quic_.read;
      return quit(s, alert::unexpected_message);
    }
    if (data.empty())
      return {};
    if (auto p = reader_.push(data); !p)
      return quit(s, p.error());
    do {
      s = step{};
      if (auto r = drain(s); !r)
        return quit(s, r.error());
      if (s.what == event::ticket)
        quic_.handler->ticket(s.data);
    } while (reader_.record_pending());
    return {};
  }

  // The last failure is QUIC's PROTOCOL_VIOLATION rather than the alert (RFC 9001 4.1.3,
  // 8.4).
  [[nodiscard]] bool protocol_violation() const noexcept
    requires is_quic<P>
  {
    return quic_.violation;
  }

  // Handles at most one record of `in`; see the file comment.
  [[nodiscard]] step receive(std::span<std::byte> in, std::span<std::byte> out) noexcept
    requires(!is_quic<P>)
  {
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
    // RFC 8449 4: a protected record whose TLSInnerPlaintext exceeds the limit we
    // advertised (and the peer acknowledged) is record_overflow. Every suite's tag is 16.
    // Early data being skipped was sent before the client could read our limit: such a
    // record is skipped (RFC 8446 4.2.10), and only one that opens is held to it.
    bool over_limit = false;
    if constexpr (own_limit != 0) {
      over_limit = limit_.enforce &&
                   rec[0] == static_cast<std::byte>(content_type::application_data) &&
                   f->size > record_header_size + 16 + own_limit;
      if (over_limit && rules_.early_data_skip == 0)
        return fail(s, alert::record_overflow);
    }
    auto opened = open_record(rec);
    if (!opened)
      return fail(s, opened.error());
    if (opened->dropped) {
      ++stats_.records_dropped;
      // A compatibility change_cipher_spec moves nothing on (skipped early data is bounded
      // by its own budget).
      if (rec[0] == static_cast<std::byte>(content_type::change_cipher_spec) && !idle_record())
        return fail(s, alert::unexpected_message);
      return finish(s);
    }
    if (over_limit)
      return fail(s, alert::record_overflow);
    switch (opened->type) {
    case content_type::alert:
      return on_alert(s, opened->content);
    case content_type::handshake:
      idle_records_ = 0;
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
        idle_records_ = 0;
        s.what = event::data;
        s.data = opened->content;
      } else if (!idle_record()) {
        return fail(s, alert::unexpected_message);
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
                                         std::span<std::byte> out) noexcept
    requires(!is_quic<P>)
  {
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
      const std::size_t n = std::min({max_content(), data.size() - w.consumed, room - overhead});
      result<std::size_t> sealed = std::unexpected(alert::internal_error);
      visit_active(write_, [&](auto& p) {
        sealed = p.seal(content_type::application_data, data.subspan(w.consumed, n), 0,
                        out_.subspan(pos_));
      });
      if (!sealed)
        break;
      pos_ += *sealed;
      w.consumed += n;
      update_answered_ = false;
    }
    w.written = pos_;
    return w;
  }

  // Sends a KeyUpdate (4.6.3) and moves to the next sending key; `ask_peer` sets
  // update_requested. Its size in `out`.
  [[nodiscard]] result<std::size_t> update_key(bool ask_peer, std::span<std::byte> out) noexcept
    requires(!is_quic<P>)
  {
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
  [[nodiscard]] result<std::size_t> close(std::span<std::byte> out) noexcept
    requires(!is_quic<P>)
  {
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
  // Every public call that writes starts with begin_output(out): what it writes goes to
  // out_ from offset 0, pos_ is the end of what is complete, and at most one handshake
  // record is open (rec_, len_) until close_record() frames or seals it.

  void begin_output(std::span<std::byte> out) noexcept {
    out_ = out;
    pos_ = 0;
    open_ = open_kind::none;
  }

  // Whether a write key is installed (records we send are sealed).
  [[nodiscard]] bool writing_protected() const noexcept { return write_.index() != 0; }

  // Seals or frames the open handshake record.
  result<void> close_record() noexcept {
    if constexpr (is_quic<P>)
      return {}; // no records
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

  // Closes the open record, then appends alert `a` (plaintext or sealed, as the write side
  // stands); internal_error when it does not fit.
  result<void> write_alert(alert a) noexcept {
    if constexpr (is_quic<P>)
      return {}; // QUIC sends the alert as CRYPTO_ERROR (RFC 9001 4.8)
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
    visit_active(write_, [&](auto& p) {
      sealed = p.seal(content_type::alert, body, 0, out_.subspan(pos_));
    });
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
    if constexpr (is_quic<P>) {
      // RFC 9001 4.1.3: each message goes to QUIC whole, at the level we write at; `out_`
      // is scratch.
      writer w(out_);
      const auto m = begin_message(w, type);
      body(w);
      end_message(w, m);
      if (!w.ok())
        return std::unexpected(alert::internal_error);
      std::span<std::byte> msg = out_.first(w.size());
      patch(msg);
      after(std::span<const std::byte>(msg));
      if (!quic_.handler->handshake_data(quic_.write, msg))
        return std::unexpected(alert::internal_error);
      return {};
    }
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
    // Split at 2^14 bytes of content (less for a protected record when the peer set a
    // record_size_limit): move the rest past the next record's header (and this record's
    // type byte and tag), close this record, open the next.
    const std::size_t limit = prot ? max_content() : max_plaintext;
    while (len_ > limit) {
      const std::size_t over = len_ - limit;
      const std::size_t shift = record_header_size + reserve;
      const std::size_t src = rec_ + record_header_size + limit;
      if (out_.size() < src + shift + over + reserve)
        return std::unexpected(alert::internal_error);
      std::memmove(out_.data() + src + shift, out_.data() + src, over);
      len_ = limit;
      if (auto r = close_record(); !r)
        return r;
      rec_ = pos_;
      len_ = over;
      open_ = kind;
    }
    return {};
  }

  // emit() for a message that goes into the transcript as written.
  template <class Body>
  result<void> emit_hashed(handshake_type type, Body&& body) noexcept {
    return emit(
        type, body, [](std::span<std::byte>) {},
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

  // Whether the sending key has reached its usage limit and must be updated (5.5).
  [[nodiscard]] bool write_key_due() const noexcept {
    bool due = false;
    visit_active(write_, [&](const auto& p) { due = p.key_update_due(); });
    return due;
  }

  // The most content one protected record we send may hold: 2^14, or the peer's
  // record_size_limit less the content type byte (RFC 8449 4; we send no padding).
  [[nodiscard]] std::size_t max_content() const noexcept {
    if constexpr (own_limit != 0) {
      if (limit_.peer != 0)
        return std::min<std::size_t>(max_plaintext, limit_.peer - 1u);
    }
    return max_plaintext;
  }

  // The peer's record_size_limit (RFC 8449 4): at least 64 (the codec checks); a value
  // above TLS 1.3's 2^14 + 1 is taken as 2^14 + 1.
  void set_peer_limit(std::uint16_t v) noexcept {
    if constexpr (own_limit != 0)
      limit_.peer = std::min<std::uint16_t>(v, max_plaintext + 1);
  }

  // The exporter master secret (7.1), with the transcript through the server Finished.
  template <class H>
  void keep_exporter(const crypto::digest_of<H>& th) noexcept {
    if constexpr (has_exporter<P>)
      store(exp_master_, derive_secret<H>(get<H>(master_), "exp master", th).view());
  }

  // Ends a receive() step: closes the open record and reports what was written.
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

  // An alert record from the peer: close_notify closes the read side, user_canceled is
  // reported (and counted as idle), anything else fails the connection from the peer.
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
      if (!idle_record())
        return fail(s, alert::unexpected_message);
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

  // Counts a record that carries nothing (an empty application_data record, a
  // user_canceled alert, a compatibility change_cipher_spec): false once more than
  // max_idle_records come in a row, with no data or handshake record between them, so a
  // peer cannot keep the connection busy for nothing (OpenSSL's limit on empty records;
  // BoGo SendEmptyRecords, SendUserCanceledAlerts-TooMany, TooManyChangeCipherSpec).
  [[nodiscard]] bool idle_record() noexcept { return ++idle_records_ <= max_idle_records; }

  // --- Input -------------------------------------------------------------------------

  // One framed record, opened with the read key (or as plaintext before one), under
  // rules_; decrypts in place.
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
          if constexpr (is_quic<P>) {
            return std::unexpected(alert::unexpected_message); // RFC 9001 6
          } else {
            if (auto r = on_key_update(msg); !r)
              return r;
            if (auto b = reader_.check_boundary(); !b)
              return b;
            continue;
          }
        }
        if (auto r = self().on_post_handshake(msg, s); !r)
          return r;
      } else {
        [[maybe_unused]] quic_level before{};
        if constexpr (is_quic<P>)
          before = quic_.read;
        auto key_change = self().on_handshake_message(msg, s);
        if (!key_change)
          return std::unexpected(key_change.error());
        if (*key_change)
          if (auto b = reader_.check_boundary(); !b) {
            // RFC 9001 4.1.3: bytes of a level TLS has left are PROTOCOL_VIOLATION.
            if constexpr (is_quic<P>)
              quic_.violation = quic_.read != before;
            return b;
          }
      }
      if (s.what != event::none)
        return {};
    }
  }

  // A KeyUpdate from the peer (4.6.3): the next reading key, and an answer when asked.
  result<void> on_key_update(const handshake_message& m) noexcept {
    auto ku = parse_key_update(m.body);
    if (!ku)
      return std::unexpected(ku.error());
    visit_active(read_, [](auto& p) { p.update_key(); });
    ++stats_.key_updates_received;
    // 4.6.3: answer a request before sending anything else, unless we have closed; the
    // requests that come while we send no data get a single answer ("an implementation
    // which receives multiple KeyUpdates while it is silent ... respond[s] with a single
    // update"), so a flood of them is not answered one for one.
    if (ku->request == key_update_request::update_requested && !write_closed_ &&
        !update_answered_) {
      update_answered_ = true;
      return send_key_update(key_update_request::update_not_requested);
    }
    return {};
  }

  // --- Transcript and secrets ----------------------------------------------------------

  // The transcript hash kept with hash H.
  template <class H>
  transcript<H>& transcript_for() noexcept {
    return std::get<transcript<H>>(transcripts_);
  }

  // Adds a message to the transcript: to every hash's until the suite is fixed.
  void hash_message(std::span<const std::byte> m) noexcept {
    if (suite_fixed_) {
      suites::visit(suite_,
                    [&](auto s) { transcript_for<typename decltype(s)::hash>().update(m); });
      return;
    }
    std::apply([&](auto&... t) { (t.update(m), ...); }, transcripts_);
  }

  // A secret of N bytes into a stored_secret (zero-padded), and its first digest_size bytes
  // back out as hash H's.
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

  // The next level's keys. In QUIC mode the secret goes to the handler instead (RFC 9001
  // 4.1.4): the first is the Handshake level's, the second the application's.
  template <class S>
  result<void> set_read_key(std::span<const std::byte, S::hash::digest_size> secret_in) noexcept {
    if constexpr (is_quic<P>) {
      return quic_secret<S>(quic_.read, false, secret_in);
    } else {
      read_.template emplace<record_protection<S>>(secret_in, cpu_);
      return {};
    }
  }
  template <class S>
  result<void> set_write_key(std::span<const std::byte, S::hash::digest_size> secret_in) noexcept {
    if constexpr (is_quic<P>) {
      return quic_secret<S>(quic_.write, true, secret_in);
    } else {
      if (auto r = close_record(); !r)
        return r;
      write_.template emplace<record_protection<S>>(secret_in, cpu_);
      return {};
    }
  }
  // QUIC: advances level `l` (initial to handshake to application) and hands the handler
  // that level's secret; internal_error past the application level or when the handler
  // refuses it.
  template <class S>
  result<void> quic_secret(quic_level& l, bool write,
                           std::span<const std::byte> secret_in) noexcept {
    if (l == quic_level::application)
      return std::unexpected(alert::internal_error);
    l = l == quic_level::initial ? quic_level::handshake : quic_level::application;
    if (!quic_.handler->secret(l, write, S::code, secret_in))
      return std::unexpected(alert::internal_error);
    return {};
  }

  // provide()'s failure.
  result<void> quit(step& s, alert a) noexcept {
    (void)fail(s, a);
    return std::unexpected(a);
  }

  // Finished.verify_data for our side (base: our handshake traffic secret) over the
  // transcript as it stands.
  template <class S>
  crypto::digest_of<typename S::hash> finished_value(const stored_secret& base) noexcept {
    using H = typename S::hash;
    const auto key = finished_key<H>(get<H>(base));
    return verify_data<H>(key.view(), transcript_for<H>().current());
  }
  // Whether the peer's Finished `received` matches the transcript as it stands (base: the
  // peer's handshake traffic secret); compared in constant time by check_verify_data.
  template <class S>
  bool check_finished(const stored_secret& base, std::span<const std::byte> received) noexcept {
    using H = typename S::hash;
    const auto key = finished_key<H>(get<H>(base));
    return check_verify_data<H>(key.view(), transcript_for<H>().current(), received);
  }

  using protection = typename suites::template apply<protection_of>;
  using transcripts = typename suites::template apply<transcript_set>;

  enum class open_kind : std::uint8_t { none, plain, protected_ };

  handshake_reader reader_; // reassembles handshake messages in the caller's storage
  crypto::cpu_features cpu_;
  receive_rules rules_;       // what an incoming record may be now; Derived moves it on
  protection read_;           // the reading key (monostate: none yet, records are plaintext)
  protection write_;          // the sending key, likewise
  transcripts transcripts_{}; // one per hash until the suite is fixed (hash_message)
  // Client and server handshake traffic secrets, the master secret and the resumption
  // master secret (RFC 8446 7.1), each at most digest_max bytes.
  stored_secret c_hs_, s_hs_, master_, res_master_;
  connection_stats stats_;

  // Optional features (provider.hpp): no state unless selected.
  static constexpr std::uint16_t own_limit = record_size_limit_of<P>;
  struct limit_state {
    std::uint16_t peer = 0; // the peer's limit; 0: none
    bool enforce = false;   // the peer acknowledged ours: refuse records over it
  };
  struct no_exporter {};
  struct no_limit {};
  [[no_unique_address]] std::conditional_t<has_exporter<P>, stored_secret, no_exporter> exp_master_;
  [[no_unique_address]] std::conditional_t<own_limit != 0, limit_state, no_limit> limit_;
  struct quic_state {
    quic_handler* handler = nullptr;
    std::span<const std::byte> local_params;
    quic_level read = quic_level::initial;  // the level TLS reads at
    quic_level write = quic_level::initial; // the level it writes at
    bool violation = false;                 // the failure is PROTOCOL_VIOLATION
  };
  struct no_quic {};
  [[no_unique_address]] std::conditional_t<is_quic<P>, quic_state, no_quic> quic_;

  // Output of the current call (begin_output): the caller's buffer, the end of the bytes
  // written and complete in it, and the open handshake record's offset in it and content
  // length so far (valid while open_ is not none).
  std::span<std::byte> out_;
  std::size_t pos_ = 0;
  std::size_t rec_ = 0;
  std::size_t len_ = 0;
  // Size of a received handshake record whose messages are not all drained: the next
  // receive() drains more without new input and reports it consumed when done.
  std::size_t pending_record_ = 0;
  std::uint16_t suite_ = 0; // the cipher suite; meaningful once suite_fixed_
  std::uint16_t plain_version_ = legacy_record_version; // version field of plaintext records
  open_kind open_ = open_kind::none; // the kind of the open handshake record, if any
  phase phase_ = phase::handshake;
  alert failure_ = alert::close_notify; // the alert that failed the connection (phase failed)
  bool failure_from_peer_ = false;      // the peer sent failure_
  bool suite_fixed_ = false;            // the suite is chosen: one transcript from now on
  bool app_read_ = false;               // application_data records are accepted
  bool ccs_pending_ = false;  // client, compatibility mode: CCS owed before the next sealed record
  bool read_closed_ = false;  // close_notify received
  bool write_closed_ = false; // close_notify sent
  bool update_answered_ = false;  // a requested KeyUpdate was answered since the last data
  std::uint8_t idle_records_ = 0; // records in a row that carried nothing (idle_record)
};

} // namespace detail
} // namespace vtr::tls
