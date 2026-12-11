#include <vtr/x509/path.hpp>

namespace vtr::x509 {

namespace {

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool iequal(std::string_view a, std::string_view b) {
  if (a.size() != b.size())
    return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (lower(a[i]) != lower(b[i]))
      return false;
  return true;
}

// Whether DNS name `n` is within the subtree `c` (RFC 5280 4.2.1.10: `c` itself and any
// name formed by adding labels on its left). An empty constraint holds every name.
bool dns_within(std::string_view n, std::string_view c) {
  if (c.empty())
    return true;
  if (n.size() == c.size())
    return iequal(n, c);
  return n.size() > c.size() && n[n.size() - c.size() - 1] == '.' &&
         iequal(n.substr(n.size() - c.size()), c);
}

// Whether a presented name, possibly a wildcard, could stand for a name in subtree `c`:
// within it, or (a wildcard) matching `c` itself or a name above it.
bool dns_overlaps(std::string_view n, std::string_view c) {
  if (dns_within(n, c))
    return true;
  if (!n.starts_with("*."))
    return false;
  // "*.example.com" covers "x.example.com", so it meets an excluded "x.example.com" and
  // anything below it.
  const std::string_view base = n.substr(2);
  const std::size_t dot = c.find('.');
  return dot != std::string_view::npos && dot > 0 && iequal(c.substr(dot + 1), base);
}

bool ip_within(bytes ip, bytes c) {
  if (c.size() != 2 * ip.size())
    return false;
  const std::size_t n = ip.size();
  for (std::size_t i = 0; i < n; ++i)
    if (((ip[i] ^ c[i]) & c[n + i]) != std::byte{0})
      return false;
  return true;
}

// Whether the RDNs of Name `c` are a prefix of those of Name `n` (both encodings).
bool dn_within(bytes n, bytes c) {
  der::reader nr{der::reader{n}.next().value_or(der::element{}).content};
  der::reader cr{der::reader{c}.next().value_or(der::element{}).content};
  while (!cr.empty()) {
    auto a = cr.next();
    auto b = nr.next();
    if (!a || !b || !der::equal(a->encoding, b->encoding))
      return false;
  }
  return true;
}

bool within(const general_name& name, const general_name& c, bool excluded) {
  switch (name.type) {
  case name_type::dns_name:
    return excluded ? dns_overlaps(der::as_chars(name.value), der::as_chars(c.value))
                    : dns_within(der::as_chars(name.value), der::as_chars(c.value));
  case name_type::ip_address:
    return ip_within(name.value, c.value);
  case name_type::directory_name:
    return dn_within(name.value, c.value);
  default:
    return false;
  }
}

bool supported(name_type t) {
  return t == name_type::dns_name || t == name_type::ip_address || t == name_type::directory_name;
}

// Calls f(name) for each name of `subject` a constraint can apply to: its subject (as a
// directoryName, unless empty) and its subjectAltNames.
template <class F>
void for_each_subject_name(const certificate& subject, F&& f) {
  if (!subject.subject_empty() && !f(general_name{name_type::directory_name, subject.subject}))
    return;
  for_each_name(subject.san, f);
}

} // namespace

result<void> check_name_constraints(const certificate& ca, const certificate& subject) {
  if (!ca.has_name_constraints)
    return {};
  error failure = error::name_constraints;
  bool ok = true;
  for_each_subject_name(subject, [&](const general_name& n) {
    // Constraints of a type this profile does not evaluate, on a name of that type.
    if (!supported(n.type)) {
      bool constrained = false;
      auto same_type = [&](const general_name& c) {
        constrained = constrained || c.type == n.type;
        return !constrained;
      };
      for_each_subtree(ca.permitted, same_type);
      for_each_subtree(ca.excluded, same_type);
      if (constrained) {
        failure = error::unsupported_name_constraint;
        ok = false;
      }
      return ok;
    }
    bool any_permitted = false, permitted = false;
    for_each_subtree(ca.permitted, [&](const general_name& c) {
      if (c.type != n.type)
        return true;
      any_permitted = true;
      permitted = within(n, c, false);
      return !permitted;
    });
    if (any_permitted && !permitted) {
      ok = false;
      return false;
    }
    for_each_subtree(ca.excluded, [&](const general_name& c) {
      if (c.type == n.type && within(n, c, true))
        ok = false;
      return ok;
    });
    return ok;
  });
  if (!ok)
    return std::unexpected(failure);
  return {};
}

namespace detail {

namespace {

std::uint8_t purpose_flag(key_purpose p) {
  return p == key_purpose::server_auth ? eku::server_auth : eku::client_auth;
}

result<void> check_validity(const certificate& c, der::seconds now) {
  if (now < c.not_before)
    return std::unexpected(error::not_yet_valid);
  if (now > c.not_after)
    return std::unexpected(error::expired);
  return {};
}

result<void> check_leaf(const search_input& in) {
  const certificate& leaf = in.peer[0];
  if (auto r = check_validity(leaf, in.now); !r)
    return r;
  const std::uint16_t required = in.options->leaf_key_usage;
  if (leaf.has_key_usage && (leaf.key_usage & required) != required)
    return std::unexpected(error::key_usage);
  if (leaf.has_eku && (leaf.eku & purpose_flag(in.options->purpose)) == 0)
    return std::unexpected(error::extended_key_usage);
  if (!leaf.self_issued() && !leaf.has_authority_key_id)
    return std::unexpected(error::bad_extension);
  if (leaf.key.algorithm == key_algorithm::unsupported)
    return std::unexpected(error::unsupported_public_key);
  return match_host(leaf, *in.identity);
}

class search {
public:
  search(const search_input& in, std::span<std::uint8_t> path) : in_(in), path_(path) {}

  result<void> run(std::size_t& length, std::size_t& anchor) {
    path_[0] = 0;
    len_ = 1;
    auto found = extend();
    if (!found)
      return std::unexpected(found.error());
    if (!*found)
      return std::unexpected(best_);
    length = len_;
    anchor = anchor_;
    return {};
  }

private:
  const certificate& at(std::size_t k) const { return in_.peer[path_[k]]; }

  void note(error e, std::size_t depth) {
    if (!noted_ || depth > best_depth_) {
      best_ = e;
      best_depth_ = depth;
      noted_ = true;
    }
  }

  // 0 when the key identifiers agree or one is missing, 1 when they differ.
  static int key_id_rank(const certificate& child, const certificate& issuer) {
    if (child.authority_key_id.empty() || !issuer.has_subject_key_id)
      return 0;
    return der::equal(child.authority_key_id, issuer.subject_key_id) ? 0 : 1;
  }

  // The checks of `issuer` as the issuer of the certificate at the end of the path. A
  // signature check over the budget is the only error that ends the whole search.
  result<void> check_issuer(const certificate& issuer, bool anchor, bool& fatal) {
    const certificate& child = at(len_ - 1);
    if (issuer.version == 3) {
      // basicConstraints present, critical, cA TRUE (both flags are false without it).
      if (!issuer.is_ca || !issuer.basic_constraints_critical)
        return std::unexpected(error::not_a_ca);
      if (issuer.has_key_usage && (issuer.key_usage & key_usage::key_cert_sign) == 0)
        return std::unexpected(error::key_usage);
      if (issuer.has_eku && (issuer.eku & (purpose_flag(in_.options->purpose) | eku::any)) == 0)
        return std::unexpected(error::extended_key_usage);
      if (!issuer.has_subject_key_id)
        return std::unexpected(error::bad_extension);
      // An anchor is trusted as configured: its own authorityKeyIdentifier is not needed.
      if (!anchor && !issuer.self_issued() && !issuer.has_authority_key_id)
        return std::unexpected(error::bad_extension);
      // pathLenConstraint: non-self-issued intermediates between it and the leaf.
      std::size_t below = 0;
      for (std::size_t k = 1; k < len_; ++k)
        below += at(k).self_issued() ? 0 : 1;
      if (below > issuer.max_path_length)
        return std::unexpected(error::path_length_exceeded);
    } else if (!anchor) {
      return std::unexpected(error::not_a_ca);
    }
    if (auto r = check_validity(issuer, in_.now); !r)
      return r;
    if (child.sig_alg == signature_algorithm::unsupported)
      return std::unexpected(error::unsupported_signature_algorithm);
    if (issuer.key.algorithm == key_algorithm::unsupported)
      return std::unexpected(error::unsupported_public_key);
    if (!compatible(child.sig_alg, issuer.key.algorithm))
      return std::unexpected(error::bad_signature);
    if (signatures_ >= in_.options->max_signature_checks) {
      fatal = true;
      return std::unexpected(error::search_budget);
    }
    ++signatures_;
    if (!in_.verify(in_.ctx, child.sig_alg, issuer.key, child.tbs, child.signature))
      return std::unexpected(error::bad_signature);
    // Name constraints of the issuer over everything below it: the leaf always, the
    // intermediates unless self-issued.
    for (std::size_t k = 0; k < len_; ++k) {
      if (k != 0 && at(k).self_issued())
        continue;
      if (auto r = check_name_constraints(issuer, at(k)); !r)
        return r;
    }
    return {};
  }

  bool in_path(std::size_t j) const {
    for (std::size_t k = 0; k < len_; ++k)
      if (path_[k] == j)
        return true;
    return false;
  }

  // Extends the path from its last certificate: true when it reaches an anchor, false when
  // every candidate failed, an error when the budget ran out.
  result<bool> extend() {
    const certificate& child = at(len_ - 1);
    bool candidate = false;
    for (int rank = 0; rank < 2; ++rank) {
      for (std::size_t a = 0; a < in_.anchors.size(); ++a) {
        const certificate& issuer = in_.anchors[a];
        if (!der::equal(child.issuer, issuer.subject) || key_id_rank(child, issuer) != rank)
          continue;
        candidate = true;
        bool fatal = false;
        if (auto r = check_issuer(issuer, true, fatal); !r) {
          if (fatal)
            return std::unexpected(r.error());
          note(r.error(), len_);
          continue;
        }
        anchor_ = a;
        return true;
      }
      for (std::size_t j = 1; j < in_.peer.size(); ++j) {
        if (!in_.usable[j] || in_path(j))
          continue;
        const certificate& issuer = in_.peer[j];
        if (!der::equal(child.issuer, issuer.subject) || key_id_rank(child, issuer) != rank)
          continue;
        candidate = true;
        // Logical intermediates: self-issued ones (key rollover) do not count.
        std::size_t logical = issuer.self_issued() ? 0 : 1;
        for (std::size_t k = 1; k < len_; ++k)
          logical += at(k).self_issued() ? 0 : 1;
        if (logical > in_.options->max_intermediates) {
          note(error::chain_too_long, len_);
          continue;
        }
        bool fatal = false;
        if (auto r = check_issuer(issuer, false, fatal); !r) {
          if (fatal)
            return std::unexpected(r.error());
          note(r.error(), len_);
          continue;
        }
        path_[len_++] = static_cast<std::uint8_t>(j);
        auto found = extend();
        if (!found)
          return found;
        if (*found)
          return true;
        --len_;
      }
    }
    if (!candidate)
      note(error::unknown_issuer, len_);
    return false;
  }

  const search_input& in_;
  std::span<std::uint8_t> path_;
  std::size_t len_ = 0;
  std::size_t signatures_ = 0;
  std::size_t anchor_ = 0;
  error best_ = error::unknown_issuer;
  std::size_t best_depth_ = 0;
  bool noted_ = false;
};

} // namespace

result<void> verify(const search_input& in, std::span<std::uint8_t> path, std::size_t& length,
                    std::size_t& anchor) {
  if (auto r = check_leaf(in); !r)
    return r;
  search s{in, path};
  return s.run(length, anchor);
}

} // namespace detail

} // namespace vtr::x509
