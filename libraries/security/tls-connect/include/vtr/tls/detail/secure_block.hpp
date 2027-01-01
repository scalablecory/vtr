// All that one secure connection consists of, in one block of pages (vtr/tls/secure_stream.hpp),
// and how it ends: the stream's sender may still have a record at the system when the program
// lets go, so the block goes when that has come back.
#pragma once

#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/cpu_features.hpp>
#include <vtr/crypto/hmac_drbg.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/random/entropy.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/authenticate.hpp>
#include <vtr/tls/client.hpp>
#include <vtr/tls/connect_error.hpp>
#include <vtr/tls/exact_certificate.hpp>
#include <vtr/tls/provider.hpp>
#include <vtr/tls/record.hpp>
#include <vtr/tls_stream/input_owner.hpp>
#include <vtr/tls_stream/stream.hpp>
#include <vtr/tls_stream/stream_pages.hpp>
#include <vtr/x509/certificate.hpp>
#include <vtr/x509/error.hpp>
#include <vtr/x509/hostname.hpp>
#include <vtr/x509/path.hpp>
#include <vtr/x509/system_trust.hpp>

namespace vtr::tls::detail {

[[noreturn]] inline void raise_error(connect_error code) {
  switch (to_errc(code)) {
  case errc::authentication:
    raise<authentication_failure>(code);
  case errc::protocol_violation:
    raise<protocol_failure>(code);
  case errc::not_found:
    raise<state_conflict>(code);
  case errc::invalid_argument:
    raise<invalid_argument>(code);
  case errc::io_failure:
    raise<io_failure>(code);
  case errc::no_space:
    raise<out_of_space>(code);
  default:
    raise<connection_failure>(code);
  }
}

// A clock that shows less was never set: vtr is younger than that. 2025-01-01, in seconds since
// 1970.
inline constexpr std::int64_t before_vtr = 1'735'689'600;

// x509's check of the server's certificate, as x509_authenticator does it, but that it heeds
// what the system distrusts, asks it for an authority that nobody here knows, and keeps why it
// said no: the alert that a client gets of it is one word for many reasons. With `exactly` it
// takes that one certificate, in its dates, and asks nobody.
class remembering_authenticator {
public:
  static constexpr std::size_t max_chain = 8;
  explicit remembering_authenticator(x509::trusted_view trusted,
                                     exact_certificate exactly = {}) noexcept
      : trusted_(trusted), exactly_(exactly) {}

  [[nodiscard]] result<x509::public_key_view>
  authenticate(certificate_chain chain, std::string_view host, std::int64_t now) noexcept {
    // Before the chain is looked at: one that was good then may be good to such a clock.
    if (now < before_vtr) {
      why_ = connect_error::clock_not_set;
      return std::unexpected(alert::internal_error);
    }
    if (exactly_.given())
      return the_one(chain, *exactly_.given(), now);
    const auto name = x509::reference_identity::from_host(host);
    if (!name)
      return refuse(name.error());
    x509_signature_verifier<default_provider::schemes> signatures;
    x509::heeding_verifier heeds(signatures, trusted_);
    const auto check = [&](std::span<const x509::certificate> authorities) {
      return x509::verify_chain<max_chain>(chain, authorities, now, *name, heeds);
    };
    if (chain.empty())
      return refuse(x509::error::truncated);
    const auto own = x509::parse(chain[0]);
    if (!own)
      return refuse(own.error());
    const auto path = check(trusted_.certificates_for(*own));
    if (path)
      return accept(*own);
    // The system may have an authority that its list did not show, or a better one than an
    // expired one of the same name. It is believed for this check only.
    if (trusted_.system() != nullptr &&
        another_authority_may_help(path.error(), *own, now, *name)) {
      bool good = false;
      const auto try_it = [&](x509::bytes authority) {
        if (const auto root = x509::parse_trust_anchor(authority))
          good = check(std::span(&*root, 1)).has_value();
      };
      trusted_.system()->authority_for(chain, now, try_it);
      if (good)
        return accept(*own); // the server's bytes, and none of the authority's
    }
    return refuse(path.error());
  }
  // Empty while no certificate was refused.
  [[nodiscard]] std::optional<connect_error> why() const noexcept { return why_; }
  // The last second of the certificate that was accepted, since 1970; before that the least.
  [[nodiscard]] std::int64_t ends() const noexcept { return ends_; }

private:
  x509::public_key_view accept(const x509::certificate& own) noexcept {
    ends_ = own.not_after;
    return own.key;
  }
  // The server's own certificate when it is the one with the SHA-256 `expected`, and in its
  // dates. That the server has its key is for the caller to check, as with every other.
  result<x509::public_key_view> the_one(certificate_chain chain,
                                        const exact_certificate::digest& expected,
                                        std::int64_t now) noexcept {
    if (chain.empty() || crypto::sha256::hash(chain[0]) != expected) {
      why_ = connect_error::other_certificate;
      return std::unexpected(alert::bad_certificate);
    }
    const auto own = x509::parse(chain[0]);
    if (!own)
      return refuse(own.error());
    if (now < own->not_before)
      return refuse(x509::error::not_yet_valid);
    if (now > own->not_after)
      return refuse(x509::error::expired);
    return accept(*own);
  }
  // Whether `why` is about the path and not about the server's own certificate, nor about a
  // chain that is made to keep others busy.
  bool another_authority_may_help(x509::error why, const x509::certificate& own, std::int64_t now,
                                  const x509::reference_identity& name) const noexcept {
    return why != x509::error::too_many_certificates && why != x509::error::search_budget &&
           !trusted_.distrusts(own) && x509::check_leaf(own, now, name).has_value();
  }
  std::unexpected<alert> refuse(x509::error why) noexcept {
    why_ = word_for(why);
    return std::unexpected(static_cast<alert>(x509::to_alert(why)));
  }
  static connect_error word_for(x509::error why) noexcept {
    switch (why) {
    case x509::error::expired:
      return connect_error::expired;
    case x509::error::not_yet_valid:
      return connect_error::not_yet_valid;
    case x509::error::host_mismatch:
      return connect_error::other_name;
    case x509::error::unknown_issuer:
      return connect_error::unknown_authority;
    case x509::error::distrusted:
      return connect_error::distrusted;
    default:
      return connect_error::bad_certificate;
    }
  }
  x509::trusted_view trusted_;
  exact_certificate exactly_;
  std::optional<connect_error> why_;
  std::int64_t ends_ = std::numeric_limits<std::int64_t>::min();
};

// The connection: its buffers, its keys and its stream over `Stream`. It never moves. It lies in
// `pages`, which wipe it: what was sent and heard passed through it in the clear.
template <io::converted_stream Stream, tls_provider Provider = default_provider>
class secure_block {
public:
  using client_type = tls::client<Provider, remembering_authenticator>;
  using state_type = stream_state<client_type, Stream>;
  using pages = stream_pages<secure_block>;

  // For `pages`. `name` is a host name or an address, of at most x509's longest.
  secure_block(input_owner& owner, std::span<std::byte> in, exec::executor& loop,
               crypto::hmac_drbg chance, clock_ref clock, const remembering_authenticator& checks,
               Stream below, std::string_view name, std::span<const std::string_view> alpn,
               crypto::cpu_features cpu) noexcept
      : owner_(&owner), loop_(&loop), chance_(std::move(chance)), checks_(checks),
        client_({.random = chance_,
                 .clock = clock,
                 .authenticator = checks_,
                 .server_name = keep(name),
                 .alpn = alpn,
                 .request_tickets = false,
                 .cpu = cpu},
                messages_),
        state_(client_, std::move(below),
               {.in = in, .out = out_, .plain = plain_, .owner = &owner}) {}

  // The frames that the end needs, made while there is still somebody to tell when there are
  // none. Throws: out_of_space, or what the frames' allocator throws.
  void prepare_the_end() {
    end_ = make_detached(give_back(this, state_.quiesce()));
    if (!end_)
      raise_error(connect_error::no_memory);
  }
  // Gives the block back, now or when the system has let go of what it is sending: at the next
  // turns of the loop, or with a goodbye on its way within a second.
  void leave() noexcept {
    if (!goodbye_)
      state_.close();
    // It also keeps net::run from ending before the system has let go.
    limit_.emplace(*loop_, late_, loop_->now() + time::seconds(1));
    late_.token().register_callback(link_, [](io::cancel_registration* one) noexcept {
      static_cast<link*>(one)->block->state_.close();
    });
    std::exchange(end_, {}).resume(); // the block may be gone after this
  }
  // From here on the end lets a goodbye reach the server.
  void let_goodbye_out() noexcept { goodbye_ = true; }

  // Shakes hands. False when `stop` came first. Throws: connect_error.
  task<bool> shake_hands(io::cancel_token stop) {
    connect_error why{};
    try {
      const bool secure = co_await state_.handshake(stop);
      co_return secure;
    } catch (const vtr::failure& failed) {
      why = reason(failed.code());
    }
    raise_error(why);
  }

  [[nodiscard]] state_type& state() noexcept { return state_; }
  [[nodiscard]] const client_type& client() const noexcept { return client_; }
  [[nodiscard]] const remembering_authenticator& checks() const noexcept { return checks_; }
  [[nodiscard]] exec::executor& loop() const noexcept { return *loop_; }

  static void free(secure_block* one) noexcept { pages::free(pages::of(*one->owner_)); }

private:
  struct link : io::cancel_registration {
    explicit link(secure_block* one) noexcept : block(one) {}
    secure_block* block;
  };

  static task<void> give_back(secure_block* self, task<void> quiet) {
    co_await std::move(quiet);
    free(self);
  }

  std::string_view keep(std::string_view name) noexcept {
    std::memcpy(name_, name.data(), name.size());
    return {name_, name.size()};
  }

  // What went wrong in the handshake, from who said so and what was wrong.
  connect_error reason(errc code) const noexcept {
    if (const auto refused = checks_.why())
      return *refused;
    const auto said = state_.failure();
    if (!said)
      return code == errc::no_buffer_space || code == errc::no_descriptors
                 ? connect_error::no_memory
                 : connect_error::cut_off;
    const bool nothing_in_common = *said == alert::protocol_version ||
                                   *said == alert::insufficient_security ||
                                   *said == alert::handshake_failure;
    if (nothing_in_common)
      return connect_error::no_common_version;
    if (state_.peer_failed())
      return connect_error::refused;
    if (*said == alert::internal_error)
      return connect_error::no_random_numbers;
    // Before the server's first message no cipher was chosen: that was no TLS at all.
    return client_.cipher_suite() == 0 ? connect_error::not_tls : connect_error::broken;
  }

  input_owner* owner_; // its pages
  exec::executor* loop_;
  crypto::hmac_drbg chance_;
  remembering_authenticator checks_;
  char name_[x509::reference_identity::max_dns_length + 1];
  client_type client_;
  state_type state_;
  bool goodbye_ = false;
  std::coroutine_handle<> end_;
  io::cancel_source late_;
  link link_{this};
  std::optional<exec::executor::deadline> limit_;
  // A record as large as they can be, as `in` is too; small writes until they are sealed; and a
  // message of the handshake in several records, of which a chain of certificates is the largest.
  std::byte out_[max_record], plain_[4096], messages_[16384];
};

// Owns a block, and lets it go as it has to.
template <io::converted_stream Stream, tls_provider Provider>
class block_owner {
  using block_type = secure_block<Stream, Provider>;

public:
  explicit block_owner(block_type* one) noexcept : block_(one) {}
  block_owner(block_owner&& other) noexcept : block_(std::exchange(other.block_, nullptr)) {}
  block_owner& operator=(block_owner&& other) noexcept {
    if (this != &other) {
      let_go();
      block_ = std::exchange(other.block_, nullptr);
    }
    return *this;
  }
  ~block_owner() { let_go(); }
  block_type* operator->() const noexcept { return block_; }
  block_type& operator*() const noexcept { return *block_; }

private:
  void let_go() noexcept {
    if (block_ != nullptr)
      block_->leave();
  }
  block_type* block_;
};

// Throws: connect_error (bad_name, no_random_numbers, no_memory).
template <tls_provider Provider, io::converted_stream Stream, random::entropy_source Entropy>
block_owner<Stream, Provider>
make_block(exec::executor& loop, Entropy& entropy, clock_ref clock,
           const remembering_authenticator& checks, Stream below, std::string_view name,
           std::span<const std::string_view> alpn, crypto::cpu_features cpu) {
  using block = secure_block<Stream, Provider>;
  // The pages come in powers of two.
  static_assert(sizeof(typename block::pages) <= 65536,
                "a secure connection no longer fits 64 KiB");
  if (!x509::reference_identity::from_host(name) ||
      name.size() > x509::reference_identity::max_dns_length + 1)
    raise_error(connect_error::bad_name);
  auto chance = crypto::hmac_drbg::instantiate({.entropy = random::entropy_ref(entropy)});
  if (!chance)
    raise_error(connect_error::no_random_numbers);
  auto* const room = block::pages::make(loop, std::move(*chance), clock, checks, std::move(below),
                                        name, alpn, cpu);
  if (room == nullptr)
    raise_error(connect_error::no_memory);
  block& made = room->inside();
  try {
    made.prepare_the_end();
  } catch (...) {
    block::free(&made);
    throw;
  }
  return block_owner<Stream, Provider>(&made);
}

// secure_stream::finish. A read of what the server still says, and its goodbye.
template <io::converted_stream Stream, tls_provider Provider>
task<void> finish(secure_block<Stream, Provider>& block, time::duration within) {
  block.state().shutdown_write();
  io::cancel_source late;
  const exec::executor::deadline limit(block.loop(), late, block.loop().now() + within);
  std::byte dropped[256];
  for (bool more = true; more;) {
    try {
      const auto got = co_await block.state().read(vtr::lease::borrow(dropped), late.token());
      more = got.status && *got.status != 0;
    } catch (const vtr::failure&) { // it hung up without a goodbye, which is an end here
      more = false;
    }
  }
  block.state().close();
}

} // namespace vtr::tls::detail
