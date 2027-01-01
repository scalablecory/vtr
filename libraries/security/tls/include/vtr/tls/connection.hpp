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
                           std::span<std::byte, max_signed_content> out) noexcept;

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
bool visit_active(V& v, F&& f);

// What a session is bound to (RFC 8446 4.6.1, 4.2.11): Hash(u8 length || the server name
// in lower case || u8 length || the ALPN protocol). The client binds to the name alone
// (ALPN empty); the server to both. Names and protocols are at most 255 bytes on the wire.
template <crypto::hash H>
crypto::digest_of<H> session_binding(std::string_view name, std::string_view alpn) noexcept;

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
// Derived writes suite_, suite_fixed_, phase_, rules_, app_read_, plain_version_, ccs_pending_,
// c_hs_, s_hs_, master_, res_master_ (store), quic_ and limit_ directly, at its handshake's steps.
template <tls_provider P, class Derived>
class core {
  static_assert(!(quic_capable<P> && record_size_limit_of<P> != 0),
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

  // --- QUIC (with_quic<P> or with_quic_option<P>, quic.hpp) ----------------------------

  // The handshake runs over QUIC: always with with_quic<P>; with with_quic_option<P> once
  // set_quic() has given it a handler (decision 0217); never otherwise.
  [[nodiscard]] bool over_quic() const noexcept {
    if constexpr (is_quic<P>)
      return true;
    else if constexpr (has_quic_option<P>)
      return quic_.handler != nullptr;
    else
      return false;
  }

  // The handler and our transport parameters (the quic_transport_parameters body), before
  // start() or the first provide(); both must outlive the handshake. With
  // with_quic_option<P>, this is what makes the connection a QUIC one, and a connection
  // that has received a record stays on records: the call is then ignored (provide()
  // refuses).
  void set_quic(quic_handler& h, std::span<const std::byte> transport_parameters) noexcept
    requires quic_capable<P>
  {
    if constexpr (!is_quic<P>) {
      if (stats_.records_received != 0)
        return;
    }
    quic_.handler = &h;
    quic_.local_params = transport_parameters;
  }

  // Handshake bytes received at `level`, in order (the CRYPTO stream of that level). What
  // TLS sends in answer, its secrets and the peer's transport parameters go to the
  // handler. `scratch` holds the largest message we write (a server's Certificate). The
  // error is the alert (CRYPTO_ERROR 0x100 + alert), or PROTOCOL_VIOLATION when
  // protocol_violation() says so; after one, every call fails again. With
  // with_quic_option<P>, internal_error without failing the connection when it is not a
  // QUIC one (no set_quic()).
  [[nodiscard]] result<void> provide(quic_level level, std::span<const std::byte> data,
                                     std::span<std::byte> scratch) noexcept
    requires quic_capable<P>
  {
    if constexpr (!is_quic<P>) {
      if (!over_quic())
        return std::unexpected(alert::internal_error);
    }
    begin_output(scratch);
    if (phase_ == phase::failed)
      return std::unexpected(failure_);
    step s;
    if (quic_.handler == nullptr)
      return quit(s, alert::internal_error);
    // 4.1.3: TLS reads one level at a time. Bytes at an earlier level extend a flow that
    // already ended; QUIC cannot open a later one before TLS gives it the keys. A KeyUpdate
    // is unexpected_message at any level (RFC 9001 6): the earlier flow ended at a message
    // boundary, so its next byte is a message's type.
    if (level != quic_.read) {
      quic_.violation =
          level < quic_.read &&
          (data.empty() || data.front() != static_cast<std::byte>(handshake_type::key_update));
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
    requires quic_capable<P>
  {
    return quic_.violation;
  }

  // Handles at most one record of `in`; see the file comment. With with_quic_option<P>, a
  // QUIC connection fails with internal_error here (it has no records).
  [[nodiscard]] step receive(std::span<std::byte> in, std::span<std::byte> out) noexcept
    requires(!is_quic<P>)
  {
    begin_output(out);
    step s;
    if constexpr (has_quic_option<P>) {
      if (over_quic())
        return fail(s, alert::internal_error);
    }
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

  // Handshake messages in several records are put together in `storage` from here on (the
  // constructor's goes), which may be empty: such a message then fails the connection. False, and
  // nothing changes, while a part of one is held.
  [[nodiscard]] bool move_messages(std::span<std::byte> storage) noexcept {
    return reader_.move_to(storage);
  }
  // Whether a part of one is held.
  [[nodiscard]] bool mid_message() const noexcept { return !reader_.empty(); }
  // Whether `storage` has held anything.
  [[nodiscard]] bool keeps_messages() const noexcept { return reader_.used_storage(); }

  // Seals application data into records in `out`: as much of `data` as fits, in records
  // of at most 2^14 bytes, preceded by a KeyUpdate when the key is due (5.5).
  // internal_error before the handshake completes, after close() or after a failure (and,
  // like update_key() and close(), on a QUIC connection of with_quic_option<P>).
  [[nodiscard]] result<write_step> write(std::span<const std::byte> data,
                                         std::span<std::byte> out) noexcept
    requires(!is_quic<P>)
  {
    if constexpr (has_quic_option<P>) {
      if (over_quic())
        return std::unexpected(alert::internal_error);
    }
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
    if constexpr (has_quic_option<P>) {
      if (over_quic())
        return std::unexpected(alert::internal_error);
    }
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
    if constexpr (has_quic_option<P>) {
      if (over_quic())
        return std::unexpected(alert::internal_error);
    }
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
  // A writing call starts with begin_output(out); one handshake record open until close_record().

  void begin_output(std::span<std::byte> out) noexcept {
    out_ = out;
    pos_ = 0;
    open_ = open_kind::none;
  }

  [[nodiscard]] bool writing_protected() const noexcept { return write_.index() != 0; }

  // Seals or frames the open handshake record.
  result<void> close_record() noexcept;

  // A compatibility change_cipher_spec record (RFC 8446 D.4).
  result<void> write_change_cipher_spec() noexcept;

  // Before the first protected record of a client in compatibility mode.
  result<void> before_protected() noexcept {
    if (ccs_pending_)
      return write_change_cipher_spec();
    return {};
  }

  result<void> write_alert(alert a) noexcept;

  // Writes one handshake message: body(writer&) writes its body; patch(msg) may change
  // its bytes (a PSK binder); after(msg) sees the bytes that are sent (hash them there).
  // Messages are appended to the open record of the same protection, which is split at
  // 2^14 bytes.
  template <class Body, class Patch, class After>
  result<void> emit(handshake_type type, Body&& body, Patch&& patch, After&& after) noexcept;

  template <class Body>
  result<void> emit_hashed(handshake_type type, Body&& body) noexcept {
    return emit(
        type, body, [](std::span<std::byte>) {},
        [this](std::span<const std::byte> m) { hash_message(m); });
  }

  // KeyUpdate (not in the transcript), then the next sending key.
  result<void> send_key_update(key_update_request r) noexcept;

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

  step finish(step& s) noexcept {
    if (auto r = close_record(); !r)
      return fail(s, r.error());
    s.written = pos_;
    return s;
  }

  // Ends the connection with `a`: what this call wrote so far is kept (its open record
  // sealed when it can be), then the alert when there is room.
  step fail(step& s, alert a) noexcept;

  step on_alert(step& s, std::span<const std::byte> body) noexcept;

  // Counts a record that carries nothing (an empty application_data record, a
  // user_canceled alert, a compatibility change_cipher_spec): false once more than
  // max_idle_records come in a row, with no data or handshake record between them, so a
  // peer cannot keep the connection busy for nothing (OpenSSL's limit on empty records;
  // BoGo SendEmptyRecords, SendUserCanceledAlerts-TooMany, TooManyChangeCipherSpec).
  [[nodiscard]] bool idle_record() noexcept { return ++idle_records_ <= max_idle_records; }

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
  result<void> drain(step& s) noexcept;

  result<void> on_key_update(const handshake_message& m) noexcept;

  // --- Transcript and secrets ----------------------------------------------------------

  template <class H>
  transcript<H>& transcript_for() noexcept {
    return std::get<transcript<H>>(transcripts_);
  }

  // Adds a message to the transcript: to every hash's until the suite is fixed.
  void hash_message(std::span<const std::byte> m) noexcept;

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
                                std::span<const std::byte> shared) noexcept;

  // The next level's keys. In QUIC mode the secret goes to the handler instead (RFC 9001
  // 4.1.4): the first is the Handshake level's, the second the application's.
  template <class S>
  result<void> set_read_key(std::span<const std::byte, S::hash::digest_size> secret_in) noexcept {
    if constexpr (is_quic<P>) {
      return quic_secret<S>(quic_.read, false, secret_in);
    } else {
      if constexpr (has_quic_option<P>) {
        if (over_quic())
          return quic_secret<S>(quic_.read, false, secret_in);
      }
      read_.template emplace<record_protection<S>>(secret_in, cpu_);
      return {};
    }
  }
  template <class S>
  result<void> set_write_key(std::span<const std::byte, S::hash::digest_size> secret_in) noexcept;
  template <class S>
  result<void> quic_secret(quic_level& level, bool write,
                           std::span<const std::byte> secret_in) noexcept;

  // provide()'s failure.
  result<void> quit(step& s, alert a) noexcept {
    (void)fail(s, a);
    return std::unexpected(a);
  }

  // Finished.verify_data for our side (base: our handshake traffic secret) over the
  // transcript as it stands.
  template <class S>
  crypto::digest_of<typename S::hash> finished_value(const stored_secret& base) noexcept;
  template <class S>
  bool check_finished(const stored_secret& base, std::span<const std::byte> received) noexcept;

  using protection = typename suites::template apply<protection_of>;
  using transcripts = typename suites::template apply<transcript_set>;

  enum class open_kind : std::uint8_t { none, plain, protected_ };

  handshake_reader reader_; // reassembles handshake messages in the caller's storage
  crypto::cpu_features cpu_;
  receive_rules rules_;       // what an incoming record may be now; Derived moves it on
  protection read_;           // the reading key (monostate: none yet, records are plaintext)
  protection write_;          // the sending key, likewise
  transcripts transcripts_{}; // one per hash until the suite is fixed (hash_message)
  stored_secret c_hs_, s_hs_, master_, res_master_; // handshake, master, resumption (7.1)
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
  [[no_unique_address]] std::conditional_t<quic_capable<P>, quic_state, no_quic> quic_;

  std::span<std::byte> out_;       // the current call's output (begin_output)
  std::size_t pos_ = 0;            // end of the complete bytes in out_
  std::size_t rec_ = 0;            // the open handshake record's offset in out_
  std::size_t len_ = 0;            // its content length so far (while open_ is not none)
  std::size_t pending_record_ = 0; // size of a record still draining: receive() resumes it
  std::uint16_t suite_ = 0;        // the cipher suite; meaningful once suite_fixed_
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

#include <vtr/tls/detail/connection_impl.hpp> // IWYU pragma: export
