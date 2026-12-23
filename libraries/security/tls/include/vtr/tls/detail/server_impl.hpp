// The bodies of tls::server's member functions (vtr/tls/server.hpp, which declares them
// with their contracts). Part of server.hpp, which includes it at its end; included
// first, it includes server.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/tls/server.hpp> // IWYU pragma: keep

namespace vtr::tls {

template <tls_provider P, tls_signer Signer>
result<bool> server<P, Signer>::on_handshake_message(const handshake_message& m, step& s) noexcept {
  if ((state_ == state::wait_ch || state_ == state::wait_ch2) &&
      m.type == handshake_type::client_hello)
    return on_client_hello(m);
  if (state_ == state::wait_finished && m.type == handshake_type::finished)
    return on_client_finished(m, s);
  return std::unexpected(alert::unexpected_message);
}

template <tls_provider P, tls_signer Signer>
bool server<P, Signer>::same_name(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c; };
    if (lower(a[i]) != lower(b[i]))
      return false;
  }
  return true;
}

template <tls_provider P, tls_signer Signer>
result<bool> server<P, Signer>::on_client_hello(const handshake_message& m) noexcept {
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
  if (ch.legacy_compression_methods.size() != 1 || ch.legacy_compression_methods[0] != std::byte{0})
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
  if constexpr (quic_capable<P>) {
    if (auto q = check_quic_hello(ch); !q)
      return std::unexpected(q.error());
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
  if constexpr (quic_capable<P>) {
    // Only now, so that QUIC applies the parameters of the ClientHello the transcript
    // goes on with: after a HelloRetryRequest the first one's are never applied
    // (review P11T-6).
    if (this->over_quic() &&
        !this->quic_.handler->peer_parameters(exts.find(ext::quic_transport_parameters)->data))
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

template <tls_provider P, tls_signer Signer>
result<void> server<P, Signer>::check_quic_hello(const client_hello& ch) noexcept
  requires quic_capable<P>
{
  const auto& exts = ch.extensions;
  if (!this->over_quic()) {
    // RFC 9001 8.2: not over TCP (with_quic_option<P> on a connection without set_quic).
    if (exts.find(ext::quic_transport_parameters) != nullptr)
      return std::unexpected(alert::unsupported_extension);
    return {};
  }
  if (this->quic_.handler == nullptr) // with_quic<P> before set_quic()
    return std::unexpected(alert::internal_error);
  // RFC 9001 8.4: no middlebox compatibility mode (PROTOCOL_VIOLATION).
  if (!ch.legacy_session_id.empty()) {
    this->quic_.violation = true;
    return std::unexpected(alert::illegal_parameter);
  }
  // 8.1: an application protocol is negotiated, or the handshake fails.
  if (alpn_index_ >= cfg_.alpn.size())
    return std::unexpected(alert::no_application_protocol);
  // 8.2: the client's transport parameters, given to QUIC later, from the ClientHello
  // the handshake goes on with (the second after a HelloRetryRequest).
  if (exts.find(ext::quic_transport_parameters) == nullptr)
    return std::unexpected(alert::missing_extension);
  return {};
}

template <tls_provider P, tls_signer Signer>
result<bool> server<P, Signer>::send_hello_retry(const client_hello& ch,
                                                 const handshake_message& m) noexcept {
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

template <tls_provider P, tls_signer Signer>
template <class S>
result<int> server<P, Signer>::choose_psk(const extension* pk, const handshake_message& m,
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

template <tls_provider P, tls_signer Signer>
template <class S>
result<void> server<P, Signer>::answer(const client_hello& ch, const handshake_message& m,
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
    if constexpr (quic_capable<P>) {
      if (this->over_quic()) {
        w.u16(ext::quic_transport_parameters); // RFC 9001 8.2
        w.vector(2, this->quic_.local_params, 0, 0xffff);
      }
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
  if (auto w = this->template set_write_key<S>(derive_secret<H>(master, "s ap traffic", th).view());
      !w)
    return w;
  this->s_hs_ = {};
  return {};
}

template <tls_provider P, tls_signer Signer>
result<bool> server<P, Signer>::on_client_finished(const handshake_message& m, step& s) noexcept {
  result<void> r = std::unexpected(alert::internal_error);
  suites::visit(this->suite_, [&](auto suite) { r = finish<decltype(suite)>(m); });
  if (!r)
    return std::unexpected(r.error());
  state_ = state::done;
  this->phase_ = base::phase::connected;
  s.what = event::handshake_done;
  return true;
}

template <tls_provider P, tls_signer Signer>
template <class S>
result<void> server<P, Signer>::finish(const handshake_message& m) noexcept {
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

template <tls_provider P, tls_signer Signer>
template <class S>
result<void> server<P, Signer>::send_ticket(std::uint8_t index) noexcept {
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

} // namespace vtr::tls
