#include <utility>
#include <vtr/x509/detail/oids.hpp>
#include <vtr/x509/path.hpp>

namespace vtr::x509 {

namespace {

namespace oid = detail::oid;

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

// Distinguished names compare per RFC 5280 7.1 (decision 0046, amended for review
// P10C-2): attribute values in their RFC 4518 prepared form. This profile prepares the
// values whose characters are all ASCII, in a PrintableString, UTF8String, IA5String,
// BMPString or UniversalString; for those, RFC 4518's steps reduce to mapping controls
// to nothing and the other white space to SPACE (2.2), folding case (2.2 with RFC 3454
// B.2, which is A-Z to a-z on ASCII), and insignificant space handling (2.6.1: leading
// and trailing spaces dropped, inner runs compared as one). NFKC (2.3), prohibition
// (2.4) and bidi (2.5) leave ASCII unchanged. Any other value (non-ASCII, TeletexString,
// a non-string) equals only a byte-identical value; otherwise the comparison is
// `unknown`, and the caller fails closed: an unknown is outside a permitted subtree and
// inside an excluded one.
enum class match : std::uint8_t { no, yes, unknown };

// The characters of a string value of one of the types above, as code points.
struct string_value {
  bytes data;
  std::size_t unit = 0; // octets per character: 1, 2 (BMPString) or 4 (UniversalString)

  std::size_t size() const { return data.size() / unit; }
  std::uint32_t at(std::size_t i) const {
    std::uint32_t c = 0;
    for (std::size_t k = 0; k < unit; ++k)
      c = (c << 8) | static_cast<std::uint32_t>(data[i * unit + k]);
    return c;
  }
};

// The value as ASCII characters, or unit 0 when this profile cannot prepare it.
string_value ascii_value(const der::element& e) {
  std::size_t unit = 0;
  switch (e.tag) {
  case der::tag::printable_string:
  case der::tag::utf8_string:
  case der::tag::ia5_string:
    unit = 1;
    break;
  case 0x1e: // BMPString
    unit = 2;
    break;
  case 0x1c: // UniversalString
    unit = 4;
    break;
  default:
    return {};
  }
  string_value v{e.content, unit};
  if (e.content.size() % unit != 0)
    return {};
  for (std::size_t i = 0; i < v.size(); ++i)
    if (v.at(i) >= 0x80)
      return {};
  return v;
}

// RFC 4518 2.2's map on ASCII: -1 for "mapped to nothing", else the character.
int prep_map(std::uint32_t c) {
  if (c <= 0x08 || (c >= 0x0e && c <= 0x1f) || c == 0x7f)
    return -1;
  if (c >= 0x09 && c <= 0x0d)
    return ' ';
  if (c >= 'A' && c <= 'Z')
    return static_cast<int>(c - 'A' + 'a');
  return static_cast<int>(c);
}

// Reads a value's prepared form a character at a time (-1 at the end).
class prepared {
public:
  explicit prepared(string_value v) : v_(v) {}
  int next() {
    if (pending_ >= 0) {
      const int c = pending_;
      pending_ = -1;
      return c;
    }
    bool space = false;
    while (i_ < v_.size()) {
      const int c = prep_map(v_.at(i_++));
      if (c < 0)
        continue;
      if (c == ' ') {
        space = true;
        continue;
      }
      if (space && started_) { // an inner run of spaces: one
        pending_ = c;
        return ' ';
      }
      started_ = true;
      return c;
    }
    return -1; // trailing spaces dropped
  }

private:
  string_value v_;
  std::size_t i_ = 0;
  int pending_ = -1;
  bool started_ = false;
};

bool prepared_equal(string_value a, string_value b) {
  prepared x{a}, y{b};
  for (;;) {
    const int c = x.next();
    if (c != y.next())
      return false;
    if (c < 0)
      return true;
  }
}

// RFC 5280 7.3 (with 7.2): domainComponent as a DNS label, ASCII case-insensitively.
bool label_equal(string_value a, string_value b) {
  if (a.size() != b.size())
    return false;
  auto fold = [](std::uint32_t c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c; };
  for (std::size_t i = 0; i < a.size(); ++i)
    if (fold(a.at(i)) != fold(b.at(i)))
      return false;
  return true;
}

// One AttributeTypeAndValue against another (their SEQUENCE encodings).
match atv_match(bytes a, bytes b) {
  auto parse = [](bytes enc, bytes& type, der::element& value) {
    der::reader outer{enc};
    auto s = outer.enter(der::tag::sequence);
    if (!s)
      return false;
    auto t = s->oid();
    auto v = s->next();
    if (!t || !v || !s->empty())
      return false;
    type = *t;
    value = *v;
    return true;
  };
  bytes ta, tb;
  der::element va, vb;
  if (!parse(a, ta, va) || !parse(b, tb, vb))
    return match::unknown;
  if (!der::equal(ta, tb))
    return match::no;
  if (der::equal(va.encoding, vb.encoding))
    return match::yes;
  const string_value sa = ascii_value(va), sb = ascii_value(vb);
  if (sa.unit == 0 || sb.unit == 0)
    return match::unknown;
  const bool eq = oid::is(ta, oid::domain_component) ? label_equal(sa, sb) : prepared_equal(sa, sb);
  return eq ? match::yes : match::no;
}

// Two RDNs (SET encodings): the same number of attributes, paired one to one, each with
// one that matches it, in any order (so a repeated attribute matches only a repeated
// one). Values compare as an equivalence, so pairing each with the first free match is
// exact when every comparison is decided; when one was unknown and the pairing fails,
// the answer is unknown (failing closed). An RDN of more than 64 attributes is unknown.
match rdn_match(bytes a, bytes b) {
  auto content = [](bytes enc, der::reader& r) {
    der::reader outer{enc};
    auto s = outer.enter(der::tag::set);
    if (!s)
      return false;
    r = *s;
    return true;
  };
  der::reader ra, rb;
  if (!content(a, ra) || !content(b, rb))
    return match::unknown;
  std::size_t na = 0, nb = 0;
  for (der::reader r = ra; !r.empty(); ++na)
    if (!r.next())
      return match::unknown;
  for (der::reader r = rb; !r.empty(); ++nb)
    if (!r.next())
      return match::unknown;
  if (na != nb)
    return match::no;
  if (nb > 64)
    return match::unknown;
  std::uint64_t used = 0;
  bool unknown = false, saw_unknown = false;
  while (!ra.empty()) {
    const auto x = ra.next();
    // The first free attribute that matches; else the first free one that may.
    std::size_t yes = nb, maybe = nb, k = 0;
    bool any = false;
    for (der::reader r = rb; !r.empty() && yes == nb; ++k) {
      const auto y = r.next();
      const match m = atv_match(x->encoding, y->encoding);
      saw_unknown = saw_unknown || m == match::unknown;
      any = any || m != match::no;
      const bool free = (used >> k & 1u) == 0;
      if (free && m == match::yes)
        yes = k;
      else if (free && m == match::unknown && maybe == nb)
        maybe = k;
    }
    if (!any) // nothing in `b` can match it
      return match::no;
    const std::size_t pick = yes != nb ? yes : maybe;
    if (pick == nb) // its matches are taken
      return saw_unknown ? match::unknown : match::no;
    used |= std::uint64_t{1} << pick;
    unknown = unknown || pick != yes;
  }
  return unknown ? match::unknown : match::yes;
}

// Whether the RDNs of Name `c` are a prefix of those of Name `n` (both encodings), RDN
// by RDN as rdn_match compares them.
match dn_within(bytes n, bytes c) {
  der::reader nr{der::reader{n}.next().value_or(der::element{}).content};
  der::reader cr{der::reader{c}.next().value_or(der::element{}).content};
  bool unknown = false;
  while (!cr.empty()) {
    auto a = cr.next();
    if (!a)
      return match::unknown;
    if (nr.empty())
      return match::no;
    auto b = nr.next();
    if (!b)
      return match::unknown;
    const match m = rdn_match(b->encoding, a->encoding);
    if (m == match::no)
      return match::no;
    unknown = unknown || m == match::unknown;
  }
  return unknown ? match::unknown : match::yes;
}

bool within(const general_name& name, const general_name& c, bool excluded) {
  switch (name.type) {
  case name_type::dns_name:
    return excluded ? dns_overlaps(der::as_chars(name.value), der::as_chars(c.value))
                    : dns_within(der::as_chars(name.value), der::as_chars(c.value));
  case name_type::ip_address:
    return ip_within(name.value, c.value);
  case name_type::directory_name: {
    const match m = dn_within(name.value, c.value);
    return m == match::yes || (excluded && m == match::unknown);
  }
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

namespace detail {

result<void> check_name_constraints(const certificate& ca, const certificate& subject,
                                    std::size_t& budget) {
  if (!ca.has_name_constraints)
    return {};
  error failure = error::name_constraints;
  bool ok = true;
  // Every subtree visited for a name costs one unit of the budget.
  auto spend = [&] {
    if (budget == 0) {
      failure = error::search_budget;
      ok = false;
      return false;
    }
    --budget;
    return true;
  };
  for_each_subject_name(subject, [&](const general_name& n) {
    // Constraints of a type this profile does not evaluate, on a name of that type.
    if (!supported(n.type)) {
      bool constrained = false;
      auto same_type = [&](const general_name& c) {
        if (!spend())
          return false;
        constrained = constrained || c.type == n.type;
        return !constrained;
      };
      for_each_subtree(ca.permitted, same_type);
      if (ok)
        for_each_subtree(ca.excluded, same_type);
      if (ok && constrained) {
        failure = error::unsupported_name_constraint;
        ok = false;
      }
      return ok;
    }
    bool any_permitted = false, permitted = false;
    for_each_subtree(ca.permitted, [&](const general_name& c) {
      if (!spend())
        return false;
      if (c.type != n.type)
        return true;
      any_permitted = true;
      permitted = within(n, c, false);
      return !permitted;
    });
    if (!ok)
      return false;
    if (any_permitted && !permitted) {
      ok = false;
      return false;
    }
    for_each_subtree(ca.excluded, [&](const general_name& c) {
      if (!spend())
        return false;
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

} // namespace detail

result<void> check_name_constraints(const certificate& ca, const certificate& subject) {
  std::size_t unlimited = SIZE_MAX;
  return detail::check_name_constraints(ca, subject, unlimited);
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

} // namespace

} // namespace detail

result<void> check_leaf(const certificate& leaf, der::seconds now,
                        const reference_identity& identity, const verify_options& options) {
  if (auto r = detail::check_validity(leaf, now); !r)
    return r;
  const std::uint16_t required = options.leaf_key_usage;
  if (leaf.has_key_usage && (leaf.key_usage & required) != required)
    return std::unexpected(error::key_usage);
  if (leaf.has_eku && (leaf.eku & detail::purpose_flag(options.purpose)) == 0)
    return std::unexpected(error::extended_key_usage);
  if (!leaf.self_issued() && !leaf.has_authority_key_id)
    return std::unexpected(error::bad_extension);
  if (leaf.key.algorithm == key_algorithm::unsupported)
    return std::unexpected(error::unsupported_public_key);
  return match_host(leaf, identity);
}

namespace detail {

namespace {

class search {
public:
  search(const search_input& in, std::span<std::uint8_t> path)
      : in_(in), path_(path), names_left_(in.options->max_name_comparisons) {}

  result<void> run(std::size_t& length, std::size_t& anchor) {
    path_[0] = 0;
    len_ = 1;
    auto found = extend();
    if (!found) {
      length = path_[len_ - 1];
      return std::unexpected(found.error());
    }
    if (!*found) {
      length = best_at_;
      return std::unexpected(best_);
    }
    length = len_;
    anchor = anchor_;
    return {};
  }

private:
  const certificate& at(std::size_t k) const { return in_.peer[path_[k]]; }

  // `at` is the peer certificate that the error is about, or their number for an anchor.
  void note(error e, std::size_t depth, std::size_t at) {
    if (!noted_ || depth > best_depth_) {
      best_ = e;
      best_at_ = at;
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
  // signature check over the budget is the only error that ends the whole search. `about`
  // comes in as the issuer's number, and leaves as that of a certificate below it when the
  // error is about that one.
  result<void> check_issuer(const certificate& issuer, bool anchor, bool& fatal,
                            std::size_t& about) {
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
    const std::size_t issuer_at = std::exchange(about, path_[len_ - 1]);
    if (child.sig_alg == signature_algorithm::unsupported)
      return std::unexpected(error::unsupported_signature_algorithm);
    if (issuer.key.algorithm == key_algorithm::unsupported) {
      about = issuer_at;
      return std::unexpected(error::unsupported_public_key);
    }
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
      if (auto r = check_name_constraints(issuer, at(k), names_left_); !r) {
        fatal = r.error() == error::search_budget;
        about = path_[k];
        return r;
      }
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
        std::size_t about = in_.peer.size();
        if (auto r = check_issuer(issuer, true, fatal, about); !r) {
          if (fatal)
            return std::unexpected(r.error());
          note(r.error(), len_, about);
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
          note(error::chain_too_long, len_, j);
          continue;
        }
        bool fatal = false;
        std::size_t about = j;
        if (auto r = check_issuer(issuer, false, fatal, about); !r) {
          if (fatal)
            return std::unexpected(r.error());
          note(r.error(), len_, about);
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
      note(error::unknown_issuer, len_, path_[len_ - 1]);
    return false;
  }

  const search_input& in_;
  std::span<std::uint8_t> path_;
  std::size_t len_ = 0;
  std::size_t signatures_ = 0;
  std::size_t names_left_;
  std::size_t anchor_ = 0;
  error best_ = error::unknown_issuer;
  std::size_t best_at_ = 0;
  std::size_t best_depth_ = 0;
  bool noted_ = false;
};

} // namespace

result<void> verify(const search_input& in, std::span<std::uint8_t> path, std::size_t& length,
                    std::size_t& anchor) {
  length = 0;
  if (auto r = check_leaf(in.peer[0], in.now, *in.identity, *in.options); !r)
    return r;
  search s{in, path};
  return s.run(length, anchor);
}

} // namespace detail

} // namespace vtr::x509
