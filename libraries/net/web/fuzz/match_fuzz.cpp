// Fuzzes the router's matching with a peer's request: its method, target and fields, against
// a table that uses every kind of segment, a catch-all, a from_text capture, predicates, a
// group negotiated on Accept, a HEAD route and query bindings. The
// input is lines: the first byte picks which arena allocation fails (0: none), then the
// method, the target, and fields "name:value" (the first "host" field is the Host).
//
// Properties, beyond not crashing:
//   - the route the router takes is the one a reference matcher chooses: of every route
//     whose path, method and predicates take the request, the most specific segment by
//     segment (a literal, then digits, signed, boolean and text captures, then a
//     catch-all), the first declared among equals; its handler answers "r<index>" (a
//     route of the negotiated group: any of the group's, chosen by Accept, or 406);
//   - when the reference takes a route the router answers its body or a binding's 400 or
//     500; when it takes none, the router answers 400, 404, 405, 415 or 500, never 200;
//   - a method no standard defines is 501 and nothing else is (every route's method is
//     standard); OPTIONS * is 200 with no content, whichever arena allocation fails;
//   - nothing throws: every rejection is a value.
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/arena/testing/memory.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/web/router.hpp>

namespace web = vtr::web;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

using u32 = std::uint32_t;
using sv = std::string_view;

// A from_text capture: three lowercase letters.
struct code {
  sv text;
  static std::optional<code> from_text(sv t) noexcept {
    if (t.size() != 3)
      return std::nullopt;
    for (const char c : t)
      if (c < 'a' || c > 'z')
        return std::nullopt;
    return code{t};
  }
};

using api =
    web::routes<web::get<"/", [] { return "r0"; }>, web::get<"/users/me", [] { return "r1"; }>,
                web::get<"/users/{name}", [](sv) { return "r2"; }>,
                web::put<"/users/{name}", [](sv) { return "r3"; }>,
                web::get<"/users/{id}/posts/{post}", [](u32, u32) { return "r4"; }>,
                web::get<"/files/{path...}", [](sv) { return "r5"; }>,
                web::get<"/files/index", [] { return "r6"; }>,
                web::post<"/todos", [] { return "r7"; }, web::content_type<"application/json">>,
                web::get<"/todos/{id}", [](u32) { return "r8"; }>,
                web::get<"/todos/{n}/{flag}", [](std::int32_t, bool) { return "r9"; }>,
                web::get<"/api", [] { return "r10"; }, web::header<"x-v", "1">>,
                web::get<"/api", [] { return "r11"; }, web::header<"x-v", "2">>,
                web::get<"/site", [] { return "r12"; }, web::host<"a.example">>,
                web::get<"/q", [] { return "r13"; }, web::query_is<"f", "x">>,
                web::get<"/x/{a}/{b}", [](sv, sv) { return "r14"; }>,
                web::delete_<"/users/{name}", [](sv) { return "r15"; }>,
                web::get<"/search", [](web::required_query<"q", sv>,
                                       web::query<"n", u32, 3>) { return "r16"; }>,
                web::get<"/doc", [] { return "r17"; }, web::accepts<"application/json">>,
                web::get<"/doc", [] { return "r18"; }, web::accepts<"text/html">>,
                web::head<"/h", [] { return "r19"; }>,
                web::get<"/code/{c}", [](code) { return "r20"; }>,
                // Beside /x/{a}/{b}: a 405 on /x/y/z lists a union no leaf has (built in the
                // arena, so the first byte's failure reaches it).
                web::post<"/x/y/{b}", [](sv) { return "r21"; }>>;
using table = web::detail::table<api>;

struct request {
  sv method, target, host;
  std::vector<vtr::http::field> fields;
};

// Rank of a pattern segment for precedence: lower is tried first.
int rank(const web::detail::segment& s) { return static_cast<int>(s.kind); }

// Whether route `r`'s path takes `path`, by splitting it into raw segments.
bool path_takes(const web::detail::route_info& r, sv path) {
  if (path.empty())
    path = "/";
  if (r.pat.count == 0)
    return path == "/";
  std::vector<sv> segs;
  for (const sv s : vtr::uri::path_segments(path))
    segs.push_back(s);
  const bool escaped = path.find('%') != sv::npos;
  for (std::size_t d = 0; d < r.pat.count; ++d) {
    const web::detail::segment& p = r.pat.segs[d];
    if (p.kind == web::detail::seg_kind::rest)
      return segs.size() >= d + 1;
    if (d >= segs.size())
      return false;
    if (p.kind == web::detail::seg_kind::literal) {
      if (segs[d] != p.text && !(escaped && vtr::uri::decodes_to(segs[d], p.text)))
        return false;
    } else if (!web::detail::syntax_ok(p.kind, segs[d])) {
      return false;
    }
  }
  return segs.size() == r.pat.count;
}

sv field(const request& rq, sv name) {
  for (const auto& f : rq.fields)
    if (web::equal_without_case(f.name, name))
      return f.value;
  return {};
}
bool has_field(const request& rq, sv name) {
  for (const auto& f : rq.fields)
    if (web::equal_without_case(f.name, name))
      return true;
  return false;
}

bool predicates_take(const web::detail::route_info& r, const request& rq, sv query) {
  for (std::uint8_t i = 0; i < r.npreds; ++i) {
    const auto& p = r.preds[i];
    switch (p.kind) {
    case web::detail::predicate_kind::header:
      if (!has_field(rq, p.name) || field(rq, p.name) != p.value)
        return false;
      break;
    case web::detail::predicate_kind::content_type:
      if (!has_field(rq, p.name) ||
          !web::equal_without_case(web::media_type_of(field(rq, p.name)), p.value))
        return false;
      break;
    case web::detail::predicate_kind::host:
      if (!web::equal_without_case(web::detail::host_without_port(rq.host), p.value))
        return false;
      break;
    case web::detail::predicate_kind::query: {
      const auto q = vtr::uri::query_params(query).find(p.name);
      if (!q.has_value() ||
          !vtr::uri::decodes_to(q->has_value ? q->value : sv{}, p.value, vtr::uri::plus::space))
        return false;
      break;
    }
    case web::detail::predicate_kind::accepts:
      break;
    }
  }
  return true;
}

// Whether route `i` is negotiated by an `accepts` predicate (the table's one group).
bool negotiated(std::size_t i) {
  const auto& r = table::infos[i];
  for (std::uint8_t p = 0; p < r.npreds; ++p)
    if (r.preds[p].kind == web::detail::predicate_kind::accepts)
      return true;
  return false;
}

// The reference's choice: the index of the route taken, or -1.
int reference(const request& rq, sv path, sv query) {
  int best = -1;
  for (std::size_t i = 0; i < table::count; ++i) {
    const auto& r = table::infos[i];
    const bool method = rq.method == r.method || (rq.method == "HEAD" && r.method == "GET");
    if (!method || !path_takes(r, path) || !predicates_take(r, rq, query))
      continue;
    if (best < 0) {
      best = static_cast<int>(i);
      continue;
    }
    const auto& b = table::infos[best];
    for (std::size_t d = 0; d < r.pat.count && d < b.pat.count; ++d) {
      const int x = rank(r.pat.segs[d]), y = rank(b.pat.segs[d]);
      if (x != y) {
        if (x < y)
          best = static_cast<int>(i);
        break;
      }
    }
  }
  return best;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const unsigned fail_at = data[0] % 4;
  const std::string text(reinterpret_cast<const char*>(data) + 1, size - 1);
  request rq;
  rq.host = "a.example";
  std::vector<sv> lines;
  for (std::size_t from = 0; from <= text.size();) {
    const std::size_t end = std::min(text.find('\n', from), text.size());
    lines.push_back(sv(text).substr(from, end - from));
    from = end + 1;
  }
  if (lines.size() < 2)
    return 0;
  rq.method = lines[0];
  rq.target = lines[1];
  bool host_seen = false;
  for (std::size_t i = 2; i < lines.size() && rq.fields.size() < 8; ++i) {
    const std::size_t colon = lines[i].find(':');
    if (colon == sv::npos)
      continue;
    rq.fields.push_back({lines[i].substr(0, colon), lines[i].substr(colon + 1)});
    if (!host_seen && web::equal_without_case(rq.fields.back().name, "host")) {
      rq.host = rq.fields.back().value;
      host_seen = true;
    }
  }

  static std::vector<std::byte> memory(vtr::buffer_pool::memory_required(2048, 1));
  static vtr::buffer_pool pool(memory, 2048, 1);
  // Every allocation a block of its own: the fail_at-th fails.
  vtr::alloc::testing::test_memory source;
  source.fail_at = fail_at;
  static web::router<api> router;

  vtr::http::request_head head{};
  head.method = rq.method;
  head.target = rq.target;
  head.host = rq.host;
  head.fields = rq.fields.data();
  head.field_count = static_cast<std::uint16_t>(rq.fields.size());
  vtr::alloc::arena arena(source);
  vtr::http::request hrq(head, {}, nullptr, arena);
  vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
  check(!out.empty());
  vtr::http::response rs(out);
  router(hrq, rs);
  const auto bytes = out.bytes();
  const sv body(reinterpret_cast<const char*>(bytes.data()), bytes.size());

  // Every route's method is a standard one, so a method no standard defines is 501 alone.
  const bool standard = web::detail::standard_method(rq.method);
  check(standard == (rs.status != 501));
  if (!standard)
    return 0;
  // OPTIONS * is the server's own answer: Allow with the table's methods, no content.
  if (rq.target == "*" && rq.method == "OPTIONS") {
    check(rs.status == 200 && body.empty()); // its Allow is a constant: no arena to fail
    return 0;
  }
  // The reference sees origin-form targets only; others are checked for their status.
  if (rq.target.empty() || rq.target.front() != '/') {
    check(rs.status != 200 || body.starts_with('r'));
    return 0;
  }
  const std::size_t qmark = rq.target.find('?');
  const sv path = rq.target.substr(0, qmark);
  const sv query = qmark == sv::npos ? sv{} : rq.target.substr(qmark + 1);
  const int want = reference(rq, path, query);
  if (want >= 0 && negotiated(static_cast<std::size_t>(want))) {
    // The reference does not negotiate: any route of the group by the Accept field, or 406.
    bool group_body = false;
    for (std::size_t i = 0; i < table::count; ++i)
      group_body |= negotiated(i) && body == "r" + std::to_string(i);
    check((rs.status == 200 && group_body) || rs.status == 406 || rs.status == 400 ||
          rs.status == 500);
  } else if (want >= 0) {
    const std::string expect = "r" + std::to_string(want);
    check((rs.status == 200 && body == expect) || rs.status == 400 || rs.status == 500);
  } else {
    check(rs.status == 400 || rs.status == 404 || rs.status == 405 || rs.status == 415 ||
          rs.status == 500);
  }
  return 0;
}
