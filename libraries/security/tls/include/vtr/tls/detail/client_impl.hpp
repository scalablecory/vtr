// The bodies of tls::client's member functions (vtr/tls/client.hpp, which declares them
// with their contracts). Part of client.hpp, which includes it at its end; included
// first, it includes client.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/tls/client.hpp> // IWYU pragma: keep

namespace vtr::tls {

template <tls_provider P, authenticator A>
result<std::size_t> client<P, A>::start(std::span<std::byte> out) noexcept {
  if (state_ != state::idle)
    return std::unexpected(alert::internal_error);
  state_ = state::failed_start;
  this->begin_output(out);
  std::byte ip[16];
  std::string_view host = cfg_.server_name;
  if (host.ends_with('.'))
    host.remove_suffix(1);
  host_ = host;
  if (!host.empty() && x509::parse_ip(host, ip) == 0) {
    if (!x509::valid_dns_name(host, false))
      return std::unexpected(alert::internal_error);
    sni_ = host;
  }
  if (!cfg_.random.generate(random_))
    return std::unexpected(alert::internal_error);
  if constexpr (is_quic<P>) {
    // RFC 9001 8.1: QUIC needs an application protocol from ALPN.
    if (this->quic_.handler == nullptr || cfg_.alpn.empty())
      return std::unexpected(alert::internal_error);
  }
  if (compat()) {
    if (!cfg_.random.generate(session_id_))
      return std::unexpected(alert::internal_error);
    session_id_size_ = 32;
  }
  if (auto r = make_share(groups::codes[0]); !r)
    return std::unexpected(r.error());
  if (const session* s = cfg_.resume;
      s != nullptr && s->usable(cfg_.clock.unix_ms()) && s->lifetime <= max_ticket_lifetime) {
    // A session of a suite we offer, issued under this server name (4.6.1).
    suites::visit(s->suite, [&](auto suite) {
      using H = typename decltype(suite)::hash;
      const auto b = detail::session_binding<H>(host_, {});
      offer_psk_ = s->psk_size == H::digest_size &&
                   std::memcmp(b.data(), s->name_binding.data(), H::digest_size) == 0;
    });
  }
  this->plain_version_ = 0x0301; // the first ClientHello's record (5.1)
  auto hello = write_hello({});
  if (!hello && offer_psk_) {
    // A ticket that leaves the ClientHello too large for `out` (its size is the server's
    // choice, up to 2^16 - 1): a full handshake instead, so what a server issued cannot
    // stop the client from connecting to it again (review P11T-2).
    offer_psk_ = false;
    psk_dropped_ = true;
    this->transcripts_ = {};
    this->begin_output(out);
    hello = write_hello({});
  }
  if (!hello)
    return std::unexpected(hello.error());
  if (auto r = this->close_record(); !r)
    return std::unexpected(r.error());
  this->plain_version_ = legacy_record_version;
  this->rules_.ccs_allowed = true; // from the first ClientHello to the server's Finished
  state_ = state::wait_sh;
  return this->pos_;
}

template <tls_provider P, authenticator A>
result<void> client<P, A>::make_share(std::uint16_t code) noexcept {
  bool ok = false;
  groups::visit(code, [&](auto g) {
    using G = decltype(g);
    auto k = G::generate(cfg_.random);
    if (k) {
      share_.template emplace<typename G::share>(std::move(*k));
      ok = true;
    }
  });
  share_group_ = code;
  if (!ok)
    return std::unexpected(alert::internal_error);
  return {};
}

template <tls_provider P, authenticator A>
result<void> client<P, A>::write_hello(std::span<const std::byte> cookie) noexcept {
  std::span<const std::byte> pub;
  detail::visit_active(share_, [&](const auto& k) { pub = k.public_key(); });
  const key_share_entry share{share_group_, pub};
  const session* s = cfg_.resume;
  std::uint32_t obfuscated_age = 0;
  if (offer_psk_)
    obfuscated_age = static_cast<std::uint32_t>(cfg_.clock.unix_ms() - s->received_ms) + s->age_add;
  std::byte zeros[digest_max]{};
  const auto body = [&](writer& w) {
    w.u16(tls12);
    w.bytes(random_);
    w.vector(1, std::span<const std::byte>(session_id_, session_id_size_), 0, 32);
    const auto cs = w.open(2);
    for (const std::uint16_t c : suites::codes)
      w.u16(c);
    w.close(cs, 2, 0xfffe);
    w.u8(1);
    w.u8(0);
    const auto exts = w.open(2);
    if (!sni_.empty())
      write_server_name(w, sni_);
    write_supported_groups(w, groups::codes);
    write_key_share_client(w, std::span(&share, 1));
    const std::uint16_t version = tls13;
    write_supported_versions_list(w, std::span(&version, 1));
    write_signature_algorithms(w, ext::signature_algorithms, schemes::codes);
    if (!cfg_.alpn.empty())
      write_alpn(w, cfg_.alpn);
    if constexpr (record_size_limit_of<P> != 0)
      write_record_size_limit(w, record_size_limit_of<P>);
    if constexpr (is_quic<P>) {
      w.u16(ext::quic_transport_parameters); // RFC 9001 8.2
      w.vector(2, this->quic_.local_params, 0, 0xffff);
    }
    if (!cookie.empty())
      write_cookie(w, cookie);
    if (cfg_.request_tickets || offer_psk_) {
      const std::byte modes[1] = {std::byte{1}}; // psk_dhe_ke
      write_psk_key_exchange_modes(w, modes);
    }
    if (offer_psk_) {
      const psk_identity id{s->ticket, obfuscated_age};
      const std::span<const std::byte> binder(zeros, s->psk_size);
      write_pre_shared_key_client(w, std::span(&id, 1), std::span(&binder, 1));
    }
    w.close(exts, 0, 0xffff);
  };
  // The binder (4.2.11.2): HMAC over the transcript so far and the hello up to the
  // binders list.
  const auto patch = [&](std::span<std::byte> msg) {
    if (!offer_psk_)
      return;
    suites::visit(s->suite, [&](auto suite) {
      using H = typename decltype(suite)::hash;
      constexpr std::size_t d = H::digest_size;
      auto t = this->template transcript_for<H>();
      t.update(msg.first(msg.size() - (2 + 1 + d)));
      const early_secret<H> early(s->psk.view().first(d));
      const auto key = finished_key<H>(early.binder_key(psk_kind::resumption).view());
      const auto b = verify_data<H>(key.view(), t.current());
      std::memcpy(msg.data() + msg.size() - d, b.data(), d);
    });
  };
  // What we sent, for the rule that the server answers only what was asked (4.2); a
  // hello the record cannot hold whole fails the handshake (no answer refused wrongly).
  bool recorded = true;
  const auto after = [&](std::span<const std::byte> msg) {
    this->hash_message(msg);
    sent_ = {};
    client_hello ch;
    recorded = parse_client_hello(msg.subspan(handshake_header_size), ch).has_value();
    for (std::size_t i = 0; recorded && i < ch.extensions.all().size(); ++i)
      recorded = sent_.add(ch.extensions.all()[i].type);
  };
  auto r = this->emit(handshake_type::client_hello, body, patch, after);
  return r && !recorded ? result<void>(std::unexpected(alert::internal_error)) : r;
}

// --- Handshake ---------------------------------------------------------------------

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_handshake_message(const handshake_message& m, step& s) noexcept {
  switch (state_) {
  case state::wait_sh:
  case state::wait_sh2:
    if (m.type == handshake_type::server_hello)
      return on_server_hello(m);
    break;
  case state::wait_ee:
    if (m.type == handshake_type::encrypted_extensions)
      return on_encrypted_extensions(m);
    break;
  case state::wait_cert_cr:
    if (m.type == handshake_type::certificate_request)
      return on_certificate_request(m);
    [[fallthrough]];
  case state::wait_cert:
    if (m.type == handshake_type::certificate)
      return on_certificate(m);
    break;
  case state::wait_cv:
    if (m.type == handshake_type::certificate_verify)
      return on_certificate_verify(m);
    break;
  case state::wait_finished:
    if (m.type == handshake_type::finished)
      return on_finished(m, s);
    break;
  default:
    break;
  }
  return std::unexpected(alert::unexpected_message);
}

template <tls_provider P, authenticator A>
result<void> client<P, A>::check_hello_common(const server_hello& sh) const noexcept {
  const extension* sv = sh.extensions.find(ext::supported_versions);
  if (sv == nullptr) {
    static constexpr std::byte downgrade[7] = {std::byte{0x44}, std::byte{0x4f}, std::byte{0x57},
                                               std::byte{0x4e}, std::byte{0x47}, std::byte{0x52},
                                               std::byte{0x44}};
    const auto tail = sh.random.last(8);
    if (std::memcmp(tail.data(), downgrade, 7) == 0 &&
        (tail[7] == std::byte{0} || tail[7] == std::byte{1}))
      return std::unexpected(alert::illegal_parameter);
    return std::unexpected(alert::protocol_version);
  }
  auto v = parse_selected_version(sv->data);
  if (!v)
    return std::unexpected(v.error());
  if (*v != tls13 || sh.legacy_version != tls12) // 4.1.3: legacy_version is 0x0303
    return std::unexpected(alert::illegal_parameter);
  if (sh.legacy_session_id_echo.size() != session_id_size_ ||
      std::memcmp(sh.legacy_session_id_echo.data(), session_id_, session_id_size_) != 0)
    return std::unexpected(alert::illegal_parameter);
  if (!suites::contains(sh.cipher_suite))
    return std::unexpected(alert::illegal_parameter);
  return {};
}

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_server_hello(const handshake_message& m) noexcept {
  server_hello sh;
  if (auto r = parse_server_hello(m.body, sh); !r)
    return std::unexpected(r.error());
  if (sh.hello_retry_request)
    return on_hello_retry_request(sh, m);
  if (auto r = check_hello_common(sh); !r)
    return std::unexpected(r.error());
  if (state_ == state::wait_sh2 && sh.cipher_suite != this->suite_)
    return std::unexpected(alert::illegal_parameter);
  for (const auto& e : sh.extensions.all())
    if (!sent(e.type))
      return std::unexpected(alert::unsupported_extension);
  std::size_t hash_size = 0;
  suites::visit(sh.cipher_suite,
                [&](auto suite) { hash_size = decltype(suite)::hash::digest_size; });
  if (const extension* p = sh.extensions.find(ext::pre_shared_key)) {
    auto idx = parse_pre_shared_key_server(p->data);
    if (!idx)
      return std::unexpected(idx.error());
    if (*idx != 0 || !offer_psk_ || cfg_.resume->psk_size != hash_size)
      return std::unexpected(alert::illegal_parameter);
    psk_accepted_ = true;
  }
  const extension* ks = sh.extensions.find(ext::key_share);
  if (ks == nullptr)
    return std::unexpected(alert::missing_extension);
  auto entry = parse_key_share_server(ks->data);
  if (!entry)
    return std::unexpected(entry.error());
  if (entry->group != share_group_)
    return std::unexpected(alert::illegal_parameter);
  this->suite_ = sh.cipher_suite;
  this->suite_fixed_ = true;
  this->hash_message(m.raw);
  result<void> r = std::unexpected(alert::internal_error);
  suites::visit(this->suite_, [&](auto suite) { r = key_handshake<decltype(suite)>(*entry); });
  if (!r)
    return std::unexpected(r.error());
  state_ = state::wait_ee;
  return true;
}

template <tls_provider P, authenticator A>
template <class S>
result<void> client<P, A>::key_handshake(const key_share_entry& peer) noexcept {
  result<void> r = std::unexpected(alert::internal_error);
  detail::visit_active(share_, [&](const auto& k) {
    auto shared = k.agree(peer.key_exchange);
    if (!shared) {
      r = std::unexpected(alert::illegal_parameter);
      return;
    }
    const std::span<const std::byte> psk =
        psk_accepted_
            ? std::span<const std::byte>(cfg_.resume->psk.view().first(cfg_.resume->psk_size))
            : std::span<const std::byte>{};
    this->template derive_handshake_secrets<S>(psk, shared->view());
    r = {};
  });
  share_.template emplace<std::monostate>(); // the private key is wiped (its secret dies)
  if (!r)
    return r;
  using H = typename S::hash;
  if (auto rk = this->template set_read_key<S>(base::template get<H>(this->s_hs_)); !rk)
    return rk;
  if (auto w = this->template set_write_key<S>(base::template get<H>(this->c_hs_)); !w)
    return w;
  // D.4: a change_cipher_spec before our first protected record.
  this->ccs_pending_ = compat() && !ccs_sent_;
  ccs_sent_ = true;
  return {};
}

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_hello_retry_request(const server_hello& sh,
                                                  const handshake_message& m) noexcept {
  if (state_ == state::wait_sh2)
    return std::unexpected(alert::unexpected_message); // one HelloRetryRequest (4.1.4)
  if (auto r = check_hello_common(sh); !r)
    return std::unexpected(r.error());
  for (const auto& e : sh.extensions.all())
    if (e.type != ext::cookie && !sent(e.type))
      return std::unexpected(alert::unsupported_extension);
  std::uint16_t group = share_group_;
  const extension* ks = sh.extensions.find(ext::key_share);
  if (ks != nullptr) {
    auto g = parse_key_share_hrr(ks->data);
    if (!g)
      return std::unexpected(g.error());
    if (!groups::contains(*g) || *g == share_group_)
      return std::unexpected(alert::illegal_parameter);
    group = *g;
  }
  std::span<const std::byte> cookie;
  if (const extension* c = sh.extensions.find(ext::cookie)) {
    auto v = parse_cookie(c->data);
    if (!v)
      return std::unexpected(v.error());
    cookie = *v;
  }
  if (ks == nullptr && cookie.empty())
    return std::unexpected(alert::illegal_parameter); // would change nothing (4.1.4)
  this->suite_ = sh.cipher_suite;
  this->suite_fixed_ = true;
  hello_retried_ = true;
  suites::visit(this->suite_, [&](auto suite) {
    using H = typename decltype(suite)::hash;
    auto& t = this->template transcript_for<H>();
    t.replace_with_message_hash();
    t.update(m.raw);
    if (offer_psk_ && cfg_.resume->psk_size != H::digest_size)
      offer_psk_ = false; // the ticket's hash is not the suite's (4.1.4)
  });
  if (group != share_group_)
    if (auto r = make_share(group); !r)
      return std::unexpected(r.error());
  if (compat() && !ccs_sent_) {
    if (auto r = this->write_change_cipher_spec(); !r)
      return std::unexpected(r.error());
    ccs_sent_ = true;
  }
  if (auto r = write_hello(cookie); !r)
    return std::unexpected(r.error());
  state_ = state::wait_sh2;
  return true;
}

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_encrypted_extensions(const handshake_message& m) noexcept {
  encrypted_extensions ee;
  if (auto r = parse_encrypted_extensions(m.body, ee); !r)
    return std::unexpected(r.error());
  for (const auto& e : ee.extensions.all()) {
    // We never send early data, so a server cannot accept it.
    if (e.type == ext::early_data || !sent(e.type))
      return std::unexpected(alert::unsupported_extension);
    if (e.type == ext::server_name) {
      if (auto r = parse_empty(e.data); !r)
        return std::unexpected(r.error());
    } else if (e.type == ext::alpn) {
      auto name = parse_alpn_selected(e.data);
      if (!name)
        return std::unexpected(name.error());
      std::size_t i = 0;
      while (i < cfg_.alpn.size() && cfg_.alpn[i] != *name)
        ++i;
      if (i == cfg_.alpn.size())
        return std::unexpected(alert::illegal_parameter);
      alpn_index_ = i;
    } else if (e.type == ext::record_size_limit) {
      // Only when we sent one (the check above): RFC 8449 4.
      auto v = parse_record_size_limit(e.data);
      if (!v)
        return std::unexpected(v.error());
      this->set_peer_limit(*v);
      if constexpr (record_size_limit_of<P> != 0)
        this->limit_.enforce = true; // the server knows ours from now on
    } else if (e.type == ext::quic_transport_parameters) {
      // Sent only in QUIC mode, so received only then (the check above).
      if constexpr (is_quic<P>) {
        if (!this->quic_.handler->peer_parameters(e.data))
          return std::unexpected(alert::internal_error);
      }
    }
  }
  if constexpr (is_quic<P>) {
    if (ee.extensions.find(ext::quic_transport_parameters) == nullptr)
      return std::unexpected(alert::missing_extension); // RFC 9001 8.2
    if (alpn_index_ >= cfg_.alpn.size())
      return std::unexpected(alert::no_application_protocol); // RFC 9001 8.1
  }
  this->hash_message(m.raw);
  state_ = psk_accepted_ ? state::wait_finished : state::wait_cert_cr;
  return false;
}

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_certificate_request(const handshake_message& m) noexcept {
  reader r(m.body);
  const auto context = r.vector(1, 0, 0xff);
  const auto block = r.vector(2, 2, 0xffff);
  if (!r.done())
    return std::unexpected(alert::decode_error);
  extension_list exts;
  if (auto e = parse_extensions(block, ext_context::certificate_request, exts); !e)
    return std::unexpected(e.error());
  const extension* sa = exts.find(ext::signature_algorithms);
  if (sa == nullptr)
    return std::unexpected(alert::missing_extension);
  if (auto l = parse_signature_algorithms(sa->data); !l)
    return std::unexpected(l.error());
  if (!context.empty())
    return std::unexpected(alert::illegal_parameter);
  certificate_requested_ = true;
  this->hash_message(m.raw);
  state_ = state::wait_cert;
  return false;
}

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_certificate(const handshake_message& m) noexcept {
  auto c = parse_certificate(m.body);
  if (!c)
    return std::unexpected(c.error());
  if (!c->request_context.empty())
    return std::unexpected(alert::illegal_parameter);
  std::span<const std::byte> chain[A::max_chain];
  std::size_t n = 0;
  auto it = c->entries();
  while (auto e = it.next()) {
    if (!e->extensions.empty())
      return std::unexpected(alert::unsupported_extension);
    if (n == A::max_chain)
      return std::unexpected(alert::certificate_unknown);
    chain[n++] = e->cert_data;
  }
  if (n == 0)
    return std::unexpected(alert::decode_error);
  const auto now_s = static_cast<std::int64_t>(cfg_.clock.unix_ms() / 1000);
  auto key = cfg_.authenticator.authenticate(certificate_chain(chain, n), cfg_.server_name, now_s);
  if (!key)
    return std::unexpected(key.error());
  if (auto r = keep_peer_key(*key); !r)
    return std::unexpected(r.error());
  this->hash_message(m.raw);
  state_ = state::wait_cv;
  return false;
}

template <tls_provider P, authenticator A>
result<void> client<P, A>::keep_peer_key(const x509::public_key_view& k) noexcept {
  const auto spki = k.spki;
  if (spki.size() > sizeof peer_spki_)
    return std::unexpected(alert::unsupported_certificate);
  std::memcpy(peer_spki_, spki.data(), spki.size());
  peer_key_ = x509::public_key_view{};
  peer_key_.algorithm = k.algorithm;
  peer_key_.spki = std::span<const std::byte>(peer_spki_, spki.size());
  const auto rebase = [&](std::span<const std::byte> v, std::span<const std::byte>& to) -> bool {
    if (v.empty())
      return true;
    if (v.data() < spki.data() || v.data() + v.size() > spki.data() + spki.size())
      return false;
    to = peer_key_.spki.subspan(static_cast<std::size_t>(v.data() - spki.data()), v.size());
    return true;
  };
  if (!rebase(k.key, peer_key_.key) || !rebase(k.rsa_modulus, peer_key_.rsa_modulus) ||
      !rebase(k.rsa_exponent, peer_key_.rsa_exponent))
    return std::unexpected(alert::unsupported_certificate);
  return {};
}

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_certificate_verify(const handshake_message& m) noexcept {
  auto cv = parse_certificate_verify(m.body);
  if (!cv)
    return std::unexpected(cv.error());
  if (!schemes::certificate_verify(cv->algorithm))
    return std::unexpected(alert::illegal_parameter);
  std::byte content[max_signed_content];
  std::size_t n = 0;
  suites::visit(this->suite_, [&](auto suite) {
    using H = typename decltype(suite)::hash;
    const auto th = this->template transcript_for<H>().current();
    n = certificate_verify_content(th, content);
  });
  if (!schemes::verify(cv->algorithm, peer_key_, std::span<const std::byte>(content, n),
                       cv->signature))
    return std::unexpected(alert::decrypt_error);
  scheme_ = cv->algorithm;
  this->hash_message(m.raw);
  state_ = state::wait_finished;
  return false;
}

template <tls_provider P, authenticator A>
result<bool> client<P, A>::on_finished(const handshake_message& m, step& s) noexcept {
  result<void> r = std::unexpected(alert::internal_error);
  suites::visit(this->suite_, [&](auto suite) { r = finish_handshake<decltype(suite)>(m); });
  if (!r)
    return std::unexpected(r.error());
  state_ = state::done;
  this->phase_ = base::phase::connected;
  s.what = event::handshake_done;
  return true;
}

template <tls_provider P, authenticator A>
template <class S>
result<void> client<P, A>::finish_handshake(const handshake_message& m) noexcept {
  using H = typename S::hash;
  auto fin = parse_finished(m.body, H::digest_size);
  if (!fin)
    return std::unexpected(fin.error());
  if (!this->template check_finished<S>(this->s_hs_, fin->verify_data))
    return std::unexpected(alert::decrypt_error);
  this->hash_message(m.raw);
  const auto th = this->template transcript_for<H>().current(); // ClientHello..server Finished
  this->template keep_exporter<H>(th);
  const auto c_ap = derive_secret<H>(base::template get<H>(this->master_), "c ap traffic", th);
  const auto s_ap = derive_secret<H>(base::template get<H>(this->master_), "s ap traffic", th);
  if (auto rk = this->template set_read_key<S>(s_ap.view()); !rk)
    return rk;
  this->app_read_ = true;
  this->rules_.ccs_allowed = false;
  if (certificate_requested_) {
    if (auto r = this->emit_hashed(handshake_type::certificate,
                                   [](writer& w) {
                                     w.u8(0);  // certificate_request_context
                                     w.u24(0); // no certificates
                                   });
        !r)
      return r;
  }
  const auto ours = this->template finished_value<S>(this->c_hs_);
  if (auto r = this->emit_hashed(handshake_type::finished, [&](writer& w) { w.bytes(ours); }); !r)
    return r;
  const auto th2 = this->template transcript_for<H>().current(); // ..client Finished
  base::store(this->res_master_,
              derive_secret<H>(base::template get<H>(this->master_), "res master", th2).view());
  if (auto r = this->template set_write_key<S>(c_ap.view()); !r)
    return r;
  this->c_hs_ = {};
  this->s_hs_ = {};
  this->master_ = {};
  return {};
}

// --- After the handshake -------------------------------------------------------------

template <tls_provider P, authenticator A>
result<void> client<P, A>::on_post_handshake(const handshake_message& m, step& s) noexcept {
  if (m.type != handshake_type::new_session_ticket) {
    if constexpr (is_quic<P>) {
      // RFC 9001 4.4: post-handshake client authentication is not used with QUIC.
      if (m.type == handshake_type::certificate_request)
        this->quic_.violation = true;
    }
    return std::unexpected(alert::unexpected_message);
  }
  new_session_ticket t;
  if (auto r = parse_new_session_ticket(m.body, t); !r)
    return r;
  if constexpr (is_quic<P>) {
    // RFC 9001 4.6.1: a ticket's early_data, if any, must hold 0xffffffff.
    if (const extension* e = t.extensions.find(ext::early_data)) {
      auto v = parse_early_data_ticket(e->data);
      if (!v)
        return std::unexpected(v.error());
      if (*v != 0xffffffffu) {
        this->quic_.violation = true;
        return std::unexpected(alert::illegal_parameter);
      }
    }
  }
  if (t.ticket_lifetime > max_ticket_lifetime)
    return std::unexpected(alert::illegal_parameter);
  if (t.ticket_lifetime == 0)
    return {}; // to be discarded at once (4.6.1)
  ticket_ = session{};
  suites::visit(this->suite_, [&](auto suite) {
    using H = typename decltype(suite)::hash;
    secret<H> psk;
    (void)resumption_psk<H>(base::template get<H>(this->res_master_), t.ticket_nonce, psk);
    std::memcpy(ticket_.psk.data().data(), psk.view().data(), H::digest_size);
    ticket_.psk_size = H::digest_size;
    const auto b = detail::session_binding<H>(host_, {});
    std::memcpy(ticket_.name_binding.data(), b.data(), H::digest_size);
  });
  ticket_.suite = this->suite_;
  ticket_.ticket = {}; // the caller's copy of s.data, which lives only until the next step
  ticket_.age_add = t.ticket_age_add;
  ticket_.lifetime = t.ticket_lifetime;
  ticket_.received_ms = cfg_.clock.unix_ms();
  s.what = event::ticket;
  s.data = t.ticket;
  return {};
}

} // namespace vtr::tls
