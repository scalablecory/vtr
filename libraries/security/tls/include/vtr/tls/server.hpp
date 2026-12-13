// The TLS 1.3 server (RFC 8446), sans-I/O over a static provider (decision 0045); the step
// interface, output sizing and closure are in connection.hpp.
//
// Negotiation, in the provider's order of preference: the first of its suites the client
// offers; the first of its groups the client supports and sent a share for, else (with a
// HelloRetryRequest naming it, 4.1.4) the first it supports; the credential's signature
// scheme, which the client must list. ALPN: the first of the server's protocols the
// client offers (RFC 7301 3.2). SNI (RFC 6066): with a list of names, a name not on it is
// refused (unrecognized_name) and a listed one acknowledged; without a list, any name is
// accepted and none acknowledged.
//
// Resumption: with a ticket sealer, a client that offers psk_dhe_ke gets
// `tickets_per_handshake` NewSessionTickets after its Finished; a ClientHello whose
// pre_shared_key holds a ticket that opens, has not expired and was issued for a suite of
// the negotiated suite's hash resumes with psk_dhe_ke (the binder checked first). Up to
// `max_psk_identities` identities are tried; one that does not open is skipped (a full
// handshake follows, 4.2.11). psk_ke (no ECDHE) is never accepted.
//
// Checks on the client's messages, with the alert for each:
//   a message other than the one the state expects                     unexpected_message
//   no supported_versions, or no TLS 1.3 in it                          protocol_version
//   legacy_version 0x0300 or lower (D.5)                                protocol_version
//   legacy_compression_methods other than the single null method       illegal_parameter
//   no common cipher suite, group or (without a PSK) signature scheme   handshake_failure
//   no supported_groups or key_share; no signature_algorithms without
//     a PSK; pre_shared_key without psk_key_exchange_modes (9.2, 4.2.9) missing_extension
//   a key share for a group not in supported_groups (4.2.8)            illegal_parameter
//   (shares for groups it does not implement are otherwise ignored, however many)
//   after a HelloRetryRequest: not exactly one share, for its group,
//     the suite it named no longer offered, early_data, or anything
//     but key_share, cookie, pre_shared_key and padding changed (4.1.2) illegal_parameter
//   an invalid point or an all-zero X25519 secret (7.4)                 illegal_parameter
//   a server name not among the configured names                       unrecognized_name
//   no ALPN protocol in common (RFC 7301 3.2)                           no_application_protocol
//   a binder that does not verify for the chosen PSK (4.2.11)           decrypt_error
//   a Finished that does not verify                                     decrypt_error
// The codec's own checks (handshake.hpp) and the record layer's (record.hpp) come first.
// Over TCP, quic_transport_parameters is unsupported_extension (RFC 9001 8.2); in QUIC
// mode (quic.hpp) a legacy_session_id is PROTOCOL_VIOLATION, no ALPN protocol (or none
// offered) no_application_protocol, and no quic_transport_parameters missing_extension.
// 0-RTT is rejected (decision 0045): early data a client sends anyway is skipped by the
// record layer, up to `early_data_skip` bytes (4.2.10). A client Certificate or
// EndOfEarlyData is unexpected_message (none was requested or accepted).
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/crypto/ecdsa.hpp>
#include <vtr/crypto/ed25519.hpp>
#include <vtr/tls/connection.hpp>
#include <vtr/tls/ticket.hpp>

namespace vtr::tls {

// The signature scheme a signing key produces (RFC 8446 4.2.3). crypto's signers are
// named here; another signer type names it as `static constexpr std::uint16_t tls_scheme`.
template <class S>
struct signer_scheme {};
template <class S>
  requires requires {
    { S::tls_scheme } -> std::convertible_to<std::uint16_t>;
  }
struct signer_scheme<S> {
  static constexpr std::uint16_t code = S::tls_scheme;
};
template <>
struct signer_scheme<crypto::ecdsa_p256_sha256::signer> {
  static constexpr std::uint16_t code = scheme_code::ecdsa_secp256r1_sha256;
};
template <>
struct signer_scheme<crypto::ecdsa_p384_sha384::signer> {
  static constexpr std::uint16_t code = scheme_code::ecdsa_secp384r1_sha384;
};
template <>
struct signer_scheme<crypto::ed25519::signer> {
  static constexpr std::uint16_t code = scheme_code::ed25519;
};

template <class S>
concept tls_signer = requires { signer_scheme<S>::code; };

namespace detail {
template <class Sig>
std::span<const std::byte> signature_bytes(const Sig& s) noexcept {
  if constexpr (requires { s.view(); })
    return s.view();
  else
    return std::span<const std::byte>(s);
}
} // namespace detail

template <tls_provider P, tls_signer Signer>
struct server_config {
  // The generator of the random, the key shares, ticket_age_add and the signatures. No
  // default.
  typename P::random& random;
  // The clock tickets are issued and aged by. No default.
  clock_ref clock;
  // The certificate chain (DER, leaf first) and its leaf's key.
  certificate_chain certificates;
  const Signer& key;
  // Application protocols, in preference order (RFC 7301).
  std::span<const std::string_view> alpn = {};
  // Names served (RFC 6066); empty accepts any.
  std::span<const std::string_view> server_names = {};
  // Seals and opens tickets; none: no tickets, no resumption.
  ticket_ref tickets = {};
  std::uint8_t tickets_per_handshake = 1;
  std::uint32_t ticket_lifetime = 7200; // seconds, at most 604800 (4.6.1)
  // PSK identities tried per ClientHello (each costs an AEAD open).
  std::uint8_t max_psk_identities = 4;
  // Bytes of rejected early data skipped before the client's Finished (4.2.10).
  std::uint32_t early_data_skip = 1u << 16;
  crypto::cpu_features cpu = {};
};

struct server_stats {
  std::uint64_t hello_retries = 0;
  std::uint64_t psk_accepted = 0;
  std::uint64_t psk_refused = 0; // identities that did not open, expired, or another hash
  std::uint64_t tickets_sent = 0;
  std::uint64_t tickets_not_sealed = 0;
};

// The largest ticket a sealer may produce.
inline constexpr std::size_t max_ticket = 512;

template <tls_provider P, tls_signer Signer>
class server : public detail::core<P, server<P, Signer>> {
  using base = detail::core<P, server<P, Signer>>;
  friend base;
  using suites = typename P::suites;
  using groups = typename P::groups;
  static constexpr std::uint16_t scheme = signer_scheme<Signer>::code;

public:
  using config = server_config<P, Signer>;

  // `storage` holds a handshake message split across records and bounds the largest
  // ClientHello accepted (2 KiB covers hellos with tickets; tickets are at most 512 bytes).
  server(const config& c, std::span<std::byte> storage) noexcept : base(storage, c.cpu), cfg_(c) {}

  [[nodiscard]] bool resumed() const noexcept { return psk_accepted_; }
  [[nodiscard]] std::string_view alpn() const noexcept {
    return alpn_index_ < cfg_.alpn.size() ? cfg_.alpn[alpn_index_] : std::string_view{};
  }
  // The configured name the client asked for, or empty.
  [[nodiscard]] std::string_view server_name() const noexcept {
    return name_index_ < cfg_.server_names.size() ? cfg_.server_names[name_index_]
                                                  : std::string_view{};
  }
  [[nodiscard]] std::uint16_t key_share_group() const noexcept { return group_; }
  [[nodiscard]] bool hello_retried() const noexcept { return hello_retried_; }
  [[nodiscard]] const server_stats& server_counters() const noexcept { return counters_; }

private:
  enum class state : std::uint8_t { wait_ch, wait_ch2, wait_finished, done };

  result<bool> on_handshake_message(const handshake_message& m, step& s) noexcept {
    if ((state_ == state::wait_ch || state_ == state::wait_ch2) &&
        m.type == handshake_type::client_hello)
      return on_client_hello(m);
    if (state_ == state::wait_finished && m.type == handshake_type::finished)
      return on_client_finished(m, s);
    return std::unexpected(alert::unexpected_message);
  }

  static bool same_name(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size())
      return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
      const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
      if (lower(a[i]) != lower(b[i]))
        return false;
    }
    return true;
  }

  result<bool> on_client_hello(const handshake_message& m) noexcept {
    client_hello ch;
    if (auto r = parse_client_hello(m.body, ch); !r)
      return std::unexpected(r.error());
    const bool retry = state_ == state::wait_ch2;
    // D.5: a legacy_version of 0x0300 (SSL 3.0) must be refused; anything lower is no
    // version at all.
    if (ch.legacy_version <= 0x0300)
      return std::unexpected(alert::protocol_version);
    const auto& exts = ch.extensions;
    const extension* sv = exts.find(ext::supported_versions);
    if (sv == nullptr)
      return std::unexpected(alert::protocol_version);
    auto versions = parse_supported_versions_list(sv->data);
    if (!versions)
      return std::unexpected(versions.error());
    if (!versions->contains(tls13))
      return std::unexpected(alert::protocol_version);
    if (ch.legacy_compression_methods.size() != 1 ||
        ch.legacy_compression_methods[0] != std::byte{0})
      return std::unexpected(alert::illegal_parameter);

    if (retry) {
      if (!ch.cipher_suites.contains(this->suite_))
        return std::unexpected(alert::illegal_parameter);
      // 4.1.2: the same hello but for the parts a retry may change (Go and tlsfuzzer's
      // test-tls13-shuffled-extentions refuse the others changed, reordered or dropped).
      std::array<std::byte, base::digest_max> second{};
      retry_invariant(m.body, second);
      if (second != first_hello_)
        return std::unexpected(alert::illegal_parameter);
    } else {
      const auto* it = std::find_if(std::begin(suites::codes), std::end(suites::codes),
                                    [&](std::uint16_t c) { return ch.cipher_suites.contains(c); });
      if (it == std::end(suites::codes))
        return std::unexpected(alert::handshake_failure);
      this->suite_ = *it;
      this->suite_fixed_ = true;
    }

    const extension* sg = exts.find(ext::supported_groups);
    const extension* ks = exts.find(ext::key_share);
    if (sg == nullptr || ks == nullptr)
      return std::unexpected(alert::missing_extension);
    auto offered_groups = parse_supported_groups(sg->data);
    if (!offered_groups)
      return std::unexpected(offered_groups.error());
    // Only the shares for the provider's groups are kept: the others are ignored (4.2.8,
    // 9.3), however many there are; every one must be for a group in supported_groups.
    key_share_list shares;
    if (auto r = parse_key_share_client(ks->data, shares, groups::codes, &*offered_groups); !r)
      return std::unexpected(r.error());
    const key_share_entry* chosen = nullptr;
    std::uint16_t retry_group = 0;
    if (retry) {
      chosen = shares.find(group_);
      if (chosen == nullptr || shares.total != 1)
        return std::unexpected(alert::illegal_parameter);
    } else {
      for (const std::uint16_t g : groups::codes) {
        if (!offered_groups->contains(g))
          continue;
        if (const key_share_entry* e = shares.find(g)) {
          chosen = e;
          break;
        }
        if (retry_group == 0)
          retry_group = g;
      }
      if (chosen == nullptr && retry_group == 0)
        return std::unexpected(alert::handshake_failure);
    }

    bool scheme_offered = false;
    const extension* sa = exts.find(ext::signature_algorithms);
    if (sa != nullptr) {
      auto list = parse_signature_algorithms(sa->data);
      if (!list)
        return std::unexpected(list.error());
      scheme_offered = list->contains(scheme);
    }
    name_index_ = static_cast<std::size_t>(-1);
    client_name_ = {};
    if (const extension* sn = exts.find(ext::server_name)) {
      auto name = parse_server_name(sn->data);
      if (!name)
        return std::unexpected(name.error());
      client_name_ = *name; // a view of this ClientHello: used before it returns
      if (!cfg_.server_names.empty()) {
        std::size_t i = 0;
        while (i < cfg_.server_names.size() && !same_name(cfg_.server_names[i], *name))
          ++i;
        if (i == cfg_.server_names.size())
          return std::unexpected(alert::unrecognized_name);
        name_index_ = i;
      }
    }
    alpn_index_ = static_cast<std::size_t>(-1);
    if (const extension* a = exts.find(ext::alpn)) {
      auto list = parse_alpn(a->data);
      if (!list)
        return std::unexpected(list.error());
      if (!cfg_.alpn.empty()) {
        std::size_t i = 0;
        while (i < cfg_.alpn.size() && !list->contains(cfg_.alpn[i]))
          ++i;
        if (i == cfg_.alpn.size())
          return std::unexpected(alert::no_application_protocol);
        alpn_index_ = i;
      }
    }
    if constexpr (is_quic<P>) {
      if (this->quic_.handler == nullptr)
        return std::unexpected(alert::internal_error);
      // RFC 9001 8.4: no middlebox compatibility mode (PROTOCOL_VIOLATION).
      if (!ch.legacy_session_id.empty()) {
        this->quic_.violation = true;
        return std::unexpected(alert::illegal_parameter);
      }
      // 8.1: an application protocol is negotiated, or the handshake fails.
      if (alpn_index_ >= cfg_.alpn.size())
        return std::unexpected(alert::no_application_protocol);
      // 8.2: the client's transport parameters, given to QUIC below, from the ClientHello
      // the handshake goes on with (the second after a HelloRetryRequest).
      if (exts.find(ext::quic_transport_parameters) == nullptr)
        return std::unexpected(alert::missing_extension);
    } else if (exts.find(ext::quic_transport_parameters) != nullptr) {
      return std::unexpected(alert::unsupported_extension); // RFC 9001 8.2: not over TCP
    }
    if constexpr (record_size_limit_of<P> != 0) {
      // RFC 8449 4: the client's limit applies to every protected record we send; ours is
      // answered in EncryptedExtensions. A server without the feature ignores it.
      if (const extension* l = exts.find(ext::record_size_limit)) {
        auto v = parse_record_size_limit(l->data);
        if (!v)
          return std::unexpected(v.error());
        this->set_peer_limit(*v);
      }
    }
    psk_dhe_ = false;
    const extension* modes = exts.find(ext::psk_key_exchange_modes);
    if (modes != nullptr) {
      auto list = parse_psk_key_exchange_modes(modes->data);
      if (!list)
        return std::unexpected(list.error());
      psk_dhe_ = std::find(list->begin(), list->end(), std::byte{1}) != list->end();
    }
    const extension* pk = exts.find(ext::pre_shared_key);
    if (pk != nullptr && modes == nullptr)
      return std::unexpected(alert::missing_extension);
    if (retry) {
      // 4.2.10: the client's early data all came before this hello; from here a record
      // that does not open is bad_record_mac. 4.1.2: early_data is not in the second
      // hello.
      if (exts.find(ext::early_data) != nullptr)
        return std::unexpected(alert::illegal_parameter);
      this->rules_.early_data_skip = 0;
    } else if (exts.find(ext::early_data) != nullptr) {
      this->rules_.early_data_skip = cfg_.early_data_skip;
    }
    this->rules_.ccs_allowed = true;

    if (chosen == nullptr) {
      group_ = retry_group;
      return send_hello_retry(ch, m);
    }
    if constexpr (is_quic<P>) {
      // Only now, so that QUIC applies the parameters of the ClientHello the transcript
      // goes on with: after a HelloRetryRequest the first one's are never applied
      // (review P11T-6).
      if (!this->quic_.handler->peer_parameters(exts.find(ext::quic_transport_parameters)->data))
        return std::unexpected(alert::internal_error);
    }
    group_ = chosen->group;
    result<void> r = std::unexpected(alert::internal_error);
    suites::visit(this->suite_, [&](auto suite) {
      r = answer<decltype(suite)>(ch, m, *chosen, pk, scheme_offered);
    });
    if (!r)
      return std::unexpected(r.error());
    state_ = state::wait_finished;
    return true;
  }

  // The hash of what a second ClientHello must repeat of the first (4.1.2), under the
  // suite's hash, into `out`.
  void retry_invariant(std::span<const std::byte> body,
                       std::array<std::byte, base::digest_max>& out) const noexcept {
    suites::visit(this->suite_, [&](auto suite) {
      typename decltype(suite)::hash h{};
      client_hello_retry_invariant(body, [&](std::span<const std::byte> s) { h.update(s); });
      const auto d = h.finish();
      std::copy(d.begin(), d.end(), out.begin());
    });
  }

  result<bool> send_hello_retry(const client_hello& ch, const handshake_message& m) noexcept {
    hello_retried_ = true;
    ++counters_.hello_retries;
    retry_invariant(m.body, first_hello_);
    suites::visit(this->suite_, [&](auto suite) {
      auto& t = this->template transcript_for<typename decltype(suite)::hash>();
      t.update(m.raw);
      t.replace_with_message_hash();
    });
    const auto body = [&](writer& w) {
      w.u16(tls12);
      w.bytes(hello_retry_request_random);
      w.vector(1, ch.legacy_session_id, 0, 32);
      w.u16(this->suite_);
      w.u8(0);
      const auto e = w.open(2);
      write_key_share_hrr(w, group_);
      write_selected_version(w, tls13);
      w.close(e, 6, 0xffff);
    };
    if (auto r = this->emit_hashed(handshake_type::server_hello, body); !r)
      return std::unexpected(r.error());
    if (!ch.legacy_session_id.empty()) {
      if (auto r = this->write_change_cipher_spec(); !r)
        return std::unexpected(r.error());
      ccs_sent_ = true;
    }
    state_ = state::wait_ch2;
    return true;
  }

  // The first PSK identity that opens to a live ticket of the suite's hash, with its
  // binder checked: its index, or -1 (none: a full handshake). decrypt_error for a binder
  // that does not verify.
  template <class S>
  result<int> choose_psk(const extension* pk, const handshake_message& m,
                         ticket_state& out) noexcept {
    using H = typename S::hash;
    auto offered = parse_pre_shared_key_client(pk->data);
    if (!offered)
      return std::unexpected(offered.error());
    if (!psk_dhe_ || !cfg_.tickets)
      return -1;
    const std::uint64_t now = cfg_.clock.unix_ms();
    const std::size_t tries = std::min<std::size_t>(offered->count, cfg_.max_psk_identities);
    for (std::size_t i = 0; i < tries; ++i) {
      std::byte plain[max_ticket_state];
      const std::size_t n = cfg_.tickets.open(offered->identity(i).identity, plain);
      auto t = n == 0 ? std::nullopt : decode_ticket_state(std::span(plain, n));
      crypto::wipe(plain);
      // A live ticket of the suite's hash, issued under the same server name and ALPN
      // protocol (4.6.1; a session is not carried to another name or protocol).
      if (!t || t->psk_size != H::digest_size || now < t->issued_ms ||
          now - t->issued_ms > std::uint64_t(t->lifetime) * 1000 ||
          std::memcmp(t->binding.data(), binding_.data(), H::digest_size) != 0) {
        ++counters_.psk_refused;
        continue;
      }
      // The binder (4.2.11.2): over the transcript so far and this hello without its
      // binders.
      auto tr = this->template transcript_for<H>();
      tr.update(m.raw.first(m.raw.size() - offered->binders_wire_size()));
      const early_secret<H> early(t->psk.view().first(H::digest_size));
      const auto key = finished_key<H>(early.binder_key(psk_kind::resumption).view());
      if (!check_verify_data<H>(key.view(), tr.current(), offered->binder(i)))
        return std::unexpected(alert::decrypt_error);
      out = std::move(*t);
      return static_cast<int>(i);
    }
    return -1;
  }

  template <class S>
  result<void> answer(const client_hello& ch, const handshake_message& m,
                      const key_share_entry& peer, const extension* pk,
                      bool scheme_offered) noexcept {
    using H = typename S::hash;
    {
      const auto b = detail::session_binding<H>(client_name_, alpn());
      std::memcpy(binding_.data(), b.data(), H::digest_size);
    }
    client_name_ = {};
    ticket_state psk;
    int psk_index = -1;
    if (pk != nullptr) {
      auto chosen = choose_psk<S>(pk, m, psk);
      if (!chosen)
        return std::unexpected(chosen.error());
      psk_index = *chosen;
    }
    psk_accepted_ = psk_index >= 0;
    if (psk_accepted_) {
      ++counters_.psk_accepted;
    } else {
      if (ch.extensions.find(ext::signature_algorithms) == nullptr)
        return std::unexpected(alert::missing_extension);
      if (!scheme_offered)
        return std::unexpected(alert::handshake_failure);
    }
    this->hash_message(m.raw);

    std::byte random[32];
    if (!cfg_.random.generate(random))
      return std::unexpected(alert::internal_error);
    result<void> r = std::unexpected(alert::internal_error);
    groups::visit(group_, [&](auto g) {
      using G = decltype(g);
      auto k = G::generate(cfg_.random);
      if (!k)
        return;
      auto shared = k->agree(peer.key_exchange);
      if (!shared) {
        r = std::unexpected(alert::illegal_parameter);
        return;
      }
      const key_share_entry ours{G::code, k->public_key()};
      const auto body = [&](writer& w) {
        w.u16(tls12);
        w.bytes(random);
        w.vector(1, ch.legacy_session_id, 0, 32);
        w.u16(this->suite_);
        w.u8(0);
        const auto e = w.open(2);
        if (psk_accepted_)
          write_pre_shared_key_server(w, static_cast<std::uint16_t>(psk_index));
        write_key_share_server(w, ours);
        write_selected_version(w, tls13);
        w.close(e, 6, 0xffff);
      };
      if (r = this->emit_hashed(handshake_type::server_hello, body); !r)
        return;
      const std::span<const std::byte> psk_bytes =
          psk_accepted_ ? std::span<const std::byte>(psk.psk.view().first(H::digest_size))
                        : std::span<const std::byte>{};
      this->template derive_handshake_secrets<S>(psk_bytes, shared->view());
    });
    if (!r)
      return r;
    if (!ch.legacy_session_id.empty() && !ccs_sent_) {
      if (auto c = this->write_change_cipher_spec(); !c)
        return c;
      ccs_sent_ = true;
    }
    if (auto w = this->template set_write_key<S>(base::template get<H>(this->s_hs_)); !w)
      return w;
    if (auto rk = this->template set_read_key<S>(base::template get<H>(this->c_hs_)); !rk)
      return rk;
    // The client has no keys until it has read our ServerHello: an alert refusing it comes
    // unprotected (RFC 8446 6), and is the client's.
    this->rules_.plain_alert_allowed = true;

    const auto ee = [&](writer& w) {
      const auto e = w.open(2);
      if (name_index_ < cfg_.server_names.size())
        write_empty_extension(w, ext::server_name);
      if (alpn_index_ < cfg_.alpn.size())
        write_alpn(w, cfg_.alpn.subspan(alpn_index_, 1));
      if constexpr (record_size_limit_of<P> != 0)
        if (this->limit_.peer != 0)
          write_record_size_limit(w, record_size_limit_of<P>);
      if constexpr (is_quic<P>) {
        w.u16(ext::quic_transport_parameters); // RFC 9001 8.2
        w.vector(2, this->quic_.local_params, 0, 0xffff);
      }
      w.close(e, 0, 0xffff);
    };
    if constexpr (record_size_limit_of<P> != 0)
      this->limit_.enforce = this->limit_.peer != 0; // the client reads ours before it sends
    if (auto e = this->emit_hashed(handshake_type::encrypted_extensions, ee); !e)
      return e;
    if (!psk_accepted_) {
      const auto cert = [&](writer& w) {
        w.u8(0); // certificate_request_context
        const auto list = w.open(3);
        for (const auto der : cfg_.certificates) {
          w.vector(3, der, 1, 0xffffff);
          w.u16(0); // no entry extensions
        }
        w.close(list, 0, 0xffffff);
      };
      if (auto e = this->emit_hashed(handshake_type::certificate, cert); !e)
        return e;
      std::byte content[max_signed_content];
      const std::size_t n =
          certificate_verify_content(this->template transcript_for<H>().current(), content);
      auto sig = cfg_.key.sign(cfg_.random, std::span<const std::byte>(content, n));
      if (!sig)
        return std::unexpected(alert::internal_error);
      const auto cv = [&](writer& w) {
        w.u16(scheme);
        w.vector(2, detail::signature_bytes(*sig), 1, 0xffff);
      };
      if (auto e = this->emit_hashed(handshake_type::certificate_verify, cv); !e)
        return e;
    }
    const auto fin = this->template finished_value<S>(this->s_hs_);
    if (auto e = this->emit_hashed(handshake_type::finished, [&](writer& w) { w.bytes(fin); }); !e)
      return e;
    const auto th = this->template transcript_for<H>().current(); // ..server Finished
    this->template keep_exporter<H>(th);
    const auto master = base::template get<H>(this->master_);
    base::store(c_ap_, derive_secret<H>(master, "c ap traffic", th).view());
    if (auto w =
            this->template set_write_key<S>(derive_secret<H>(master, "s ap traffic", th).view());
        !w)
      return w;
    this->s_hs_ = {};
    return {};
  }

  result<bool> on_client_finished(const handshake_message& m, step& s) noexcept {
    result<void> r = std::unexpected(alert::internal_error);
    suites::visit(this->suite_, [&](auto suite) { r = finish<decltype(suite)>(m); });
    if (!r)
      return std::unexpected(r.error());
    state_ = state::done;
    this->phase_ = base::phase::connected;
    s.what = event::handshake_done;
    return true;
  }

  template <class S>
  result<void> finish(const handshake_message& m) noexcept {
    using H = typename S::hash;
    auto fin = parse_finished(m.body, H::digest_size);
    if (!fin)
      return std::unexpected(fin.error());
    if (!this->template check_finished<S>(this->c_hs_, fin->verify_data))
      return std::unexpected(alert::decrypt_error);
    this->hash_message(m.raw);
    const auto th = this->template transcript_for<H>().current(); // ..client Finished
    base::store(this->res_master_,
                derive_secret<H>(base::template get<H>(this->master_), "res master", th).view());
    if (auto rk = this->template set_read_key<S>(base::template get<H>(c_ap_)); !rk)
      return rk;
    this->app_read_ = true;
    this->rules_ = receive_rules{};
    this->c_hs_ = {};
    c_ap_ = {};
    this->master_ = {};
    if (cfg_.tickets && psk_dhe_)
      for (std::uint8_t i = 0; i < cfg_.tickets_per_handshake; ++i)
        if (auto t = send_ticket<S>(i); !t)
          return t;
    // Every ticket this connection issues is out: the secret every ticket's PSK derives
    // from is not kept for the connection's life (review P11T-11).
    this->res_master_ = {};
    return {};
  }

  // One NewSessionTicket (4.6.1); a ticket that cannot be sealed is counted and skipped.
  template <class S>
  result<void> send_ticket(std::uint8_t index) noexcept {
    using H = typename S::hash;
    const std::byte nonce[2] = {std::byte{0}, static_cast<std::byte>(index)};
    ticket_state t;
    t.suite = this->suite_;
    t.issued_ms = cfg_.clock.unix_ms();
    t.lifetime = std::min(cfg_.ticket_lifetime, std::uint32_t{604800});
    std::byte age_add[4];
    if (!cfg_.random.generate(age_add)) {
      ++counters_.tickets_not_sealed;
      return {};
    }
    t.age_add = crypto::load_be32(age_add);
    secret<H> psk;
    (void)resumption_psk<H>(base::template get<H>(this->res_master_), nonce, psk);
    std::memcpy(t.psk.data().data(), psk.view().data(), H::digest_size);
    t.psk_size = H::digest_size;
    std::memcpy(t.binding.data(), binding_.data(), H::digest_size);
    std::byte plain[max_ticket_state];
    const std::size_t pn = encode_ticket_state(t, plain);
    std::byte ticket[max_ticket];
    const std::size_t tn = cfg_.tickets.seal(std::span<const std::byte>(plain, pn), ticket);
    crypto::wipe(plain);
    if (tn == 0) {
      ++counters_.tickets_not_sealed;
      return {};
    }
    const auto body = [&](writer& w) {
      w.u32(t.lifetime);
      w.u32(t.age_add);
      w.vector(1, nonce, 0, 255);
      w.vector(2, std::span<const std::byte>(ticket, tn), 1, 0xffff);
      w.u16(0); // no extensions: no early data (decision 0045)
    };
    if (auto e = this->emit(
            handshake_type::new_session_ticket, body, [](std::span<std::byte>) {},
            [](std::span<const std::byte>) {});
        !e)
      return e;
    ++counters_.tickets_sent;
    return {};
  }

  result<void> on_post_handshake(const handshake_message&, step&) noexcept {
    return std::unexpected(alert::unexpected_message);
  }

  config cfg_;
  typename base::stored_secret c_ap_;
  server_stats counters_;
  std::array<std::byte, base::digest_max> binding_{};     // session_binding of this connection
  std::array<std::byte, base::digest_max> first_hello_{}; // retry_invariant of the first hello
  std::string_view client_name_;                          // during on_client_hello only
  std::size_t alpn_index_ = static_cast<std::size_t>(-1);
  std::size_t name_index_ = static_cast<std::size_t>(-1);
  std::uint16_t group_ = 0;
  state state_ = state::wait_ch;
  bool psk_accepted_ = false;
  bool psk_dhe_ = false;
  bool ccs_sent_ = false;
  bool hello_retried_ = false;
};

} // namespace vtr::tls
