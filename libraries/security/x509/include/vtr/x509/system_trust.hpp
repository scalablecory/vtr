// What a system knows of certificates beyond its list of authorities, and the verifier that
// heeds it. x509-windows gives it to the `certificate_list` of its `system_anchors`; a list of
// any other origin has none.
#pragma once

#include <concepts>
#include <cstddef>
#include <span>
#include <utility>
#include <vtr/x509/certificate.hpp>

namespace vtr::x509 {

// Who is shown an authority by `system_trust::authority_for`: a reference to a callable, which
// outlives the call. The authority comes in DER, and its bytes are there only until the callable
// returns: whoever keeps it, or a certificate parsed from it, copies them. It must not throw.
class authority_taker {
public:
  template <class Take>
    requires(!std::same_as<Take, authority_taker> && std::invocable<Take&, bytes>)
  authority_taker(Take& take) noexcept
      : take_(&take), call_([](const void* to, bytes authority) {
          (*const_cast<Take*>(static_cast<const Take*>(to)))(authority);
        }) {}
  void operator()(bytes authority) const noexcept { call_(take_, authority); }

private:
  const void* take_; // the callable, which may be const or not
  void (*call_)(const void*, bytes);
};

// What a system says of a certificate whoever signed it. Any thread may ask it.
class system_trust {
public:
  system_trust() = default;
  system_trust(const system_trust&) = delete;
  system_trust& operator=(const system_trust&) = delete;
  virtual ~system_trust() = default;

  // Whether the system refuses this certificate whoever has signed it: a server's own as well
  // as one above it. True also when it cannot tell.
  [[nodiscard]] virtual bool distrusts(const certificate& cert) const noexcept = 0;

  // Shows `take` an authority that the system trusts at `now` for these certificates of a server
  // and that was not in its list: once, or not at all when it has none, or no memory. For one
  // who found `unknown_issuer`, and who then checks the chain against it as against any other. It
  // asks only the system itself, nobody on a network, may take some 60 ms of the calling thread,
  // and the system may add what it finds to its list.
  virtual void authority_for(std::span<const bytes> sent, der::seconds now,
                             authority_taker take) const noexcept {
    (void)sent, (void)now, (void)take;
  }
};

// Owns one that `new` made, or none. (std::unique_ptr would bring <memory> to every includer.)
class system_trust_owner {
public:
  system_trust_owner() = default;
  explicit system_trust_owner(const system_trust* made) noexcept : made_(made) {}
  system_trust_owner(system_trust_owner&& other) noexcept
      : made_(std::exchange(other.made_, nullptr)) {}
  system_trust_owner& operator=(system_trust_owner&& other) noexcept {
    if (this != &other)
      delete std::exchange(made_, std::exchange(other.made_, nullptr));
    return *this;
  }
  ~system_trust_owner() { delete made_; }
  [[nodiscard]] const system_trust* get() const noexcept { return made_; }

private:
  const system_trust* made_ = nullptr;
};

// Whom to believe: some authorities, and what their system knows beyond them. It owns
// neither, and both outlive it. A list gives both; a span of its certificates has lost the
// second.
class trusted_view {
public:
  trusted_view() = default;
  trusted_view(std::span<const certificate> authorities) noexcept : authorities_(authorities) {}
  // The last of `authorities` are trusted only for certificates that were issued at a date or
  // before, which `issued_until` has for each of them, latest first. `system` may be null.
  trusted_view(std::span<const certificate> authorities, std::span<const der::seconds> issued_until,
               const system_trust* system) noexcept
      : authorities_(authorities), until_(issued_until), system_(system) {}
  // A type of your own that has `distrusts` or `system` needs a `trusted()` too, or it does not
  // compile: its certificates alone would forget whom the system distrusts.
  template <class List>
    requires requires(const List& list) {
      { list.certificates() } -> std::same_as<std::span<const certificate>>;
    }
  trusted_view(const List& list) noexcept {
    if constexpr (requires { list.trusted(); }) {
      *this = list.trusted();
    } else {
      static_assert(
          !requires(List& own, const certificate& cert) { own.distrusts(cert); } &&
              !requires(List& own) { own.system(); },
          "this list knows whom its system distrusts, which would be lost here: give "
          "it a trusted() that returns a trusted_view");
      authorities_ = list.certificates();
    }
  }

  // Those that are trusted whatever a certificate's date is.
  [[nodiscard]] std::span<const certificate> certificates() const noexcept {
    return authorities_.first(authorities_.size() - until_.size());
  }
  // The others, and in the same order until when a certificate must have been issued for each.
  [[nodiscard]] std::span<const certificate> dated() const noexcept {
    return authorities_.last(until_.size());
  }
  [[nodiscard]] std::span<const der::seconds> dates() const noexcept { return until_; }
  // Those that are trusted for this certificate of a server: only its own date of issue counts,
  // not that of one between it and the authority.
  [[nodiscard]] std::span<const certificate>
  certificates_for(const certificate& server) const noexcept {
    std::size_t dated = 0;
    while (dated < until_.size() && server.not_before <= until_[dated])
      ++dated;
    return authorities_.first(authorities_.size() - until_.size() + dated);
  }
  [[nodiscard]] const system_trust* system() const noexcept { return system_; }
  [[nodiscard]] bool distrusts(const certificate& cert) const noexcept {
    return system_ != nullptr && system_->distrusts(cert);
  }

private:
  std::span<const certificate> authorities_;
  std::span<const der::seconds> until_;
  const system_trust* system_ = nullptr;
};

// A signature_verifier for `verify_chain` that checks signatures as `Signatures` does, and lets
// no certificate into a path that `List` distrusts. Both outlive it.
template <class Signatures, class List>
class heeding_verifier {
public:
  heeding_verifier(Signatures& signatures, const List& list) noexcept
      : signatures_(&signatures), list_(&list) {}
  [[nodiscard]] bool verify(signature_algorithm algorithm, const public_key_view& key,
                            bytes message, bytes signature) const noexcept {
    return signatures_->verify(algorithm, key, message, signature);
  }
  [[nodiscard]] bool distrusts(const certificate& cert) const noexcept {
    return list_->distrusts(cert);
  }

private:
  Signatures* signatures_;
  const List* list_;
};

} // namespace vtr::x509
