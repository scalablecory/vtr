// Fuzzes negotiation (RFC 9110 12.5.1) through the router: a table of negotiated groups
// (three types on one path, two image types, a POST negotiated on Accept within one
// Content-Type beside a route of another Content-Type, a PUT of one Content-Type) and a
// route with no predicate. The input is lines: the method, the target, then fields
// "name:value" (Accept and Content-Type the ones that matter, repeated or not).
//
// Properties, beyond not crashing:
//   - every Accept value the input holds rates each type the table names, and a type made
//     from the input, as the reference in accept_reference.hpp does (web::match_accept,
//     one field at a time), and web::match_accepts rates them all alike in one call;
//   - the router's answer is the reference's: of the routes whose path and method take
//     the request, a route without accepts whose Content-Type passes is taken; else the
//     negotiated route of the highest weight over every Accept field (full weight without
//     one), the first declared among equals; else the first refusing predicate's status
//     (415), 406 when a negotiated route passed its other predicates but every weight is
//     0; 405 when only the method failed, 404 when the path did, 501 for a method no
//     standard defines;
//   - nothing throws, and nothing takes the request's arena.
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/testing/arenas.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/web/router.hpp>

#include "accept_reference.hpp"

namespace web = vtr::web;

namespace {

void check(bool ok) {
  if (!ok)
    __builtin_trap();
}

using sv = std::string_view;

using api = web::routes<web::get<"/doc", [] { return "a0"; }, web::accepts<"application/json">>,
                        web::get<"/doc", [] { return "a1"; }, web::accepts<"text/html">>,
                        web::get<"/doc", [] { return "a2"; }, web::accepts<"text/plain">>,
                        web::get<"/img", [] { return "a3"; }, web::accepts<"image/png">>,
                        web::get<"/img", [] { return "a4"; }, web::accepts<"image/webp">>,
                        web::post<"/up", [] { return "a5"; }, web::content_type<"application/json">,
                                  web::accepts<"application/json">>,
                        web::post<"/up", [] { return "a6"; }, web::content_type<"application/json">,
                                  web::accepts<"text/csv">>,
                        web::post<"/up", [] { return "a7"; }, web::content_type<"text/plain">>,
                        web::put<"/up", [] { return "a8"; }, web::content_type<"application/xml">>,
                        web::get<"/any", [] { return "a9"; }>>;

// Each route as the reference sees it: method, path segment, Content-Type, accepted type.
struct route_model {
  sv method, path, content_type, accepts;
};
constexpr route_model routes[] = {
    {"GET", "doc", {}, "application/json"},
    {"GET", "doc", {}, "text/html"},
    {"GET", "doc", {}, "text/plain"},
    {"GET", "img", {}, "image/png"},
    {"GET", "img", {}, "image/webp"},
    {"POST", "up", "application/json", "application/json"},
    {"POST", "up", "application/json", "text/csv"},
    {"POST", "up", "text/plain", {}},
    {"PUT", "up", "application/xml", {}},
    {"GET", "any", {}, {}},
};
constexpr std::size_t route_count = std::size(routes);
static_assert(route_count == web::route_count<api>);

struct request {
  sv method, target;
  std::vector<vtr::http::field> fields;
  std::vector<sv> accepts;        // every Accept field's value, in order
  std::optional<sv> content_type; // the first Content-Type's value
};

// A Content-Type's media type: before any ';', without OWS around it.
sv media_type(sv value) {
  value = value.substr(0, value.find(';'));
  while (!value.empty() && web_fuzz::is_space(value.front()))
    value.remove_prefix(1);
  while (!value.empty() && web_fuzz::is_space(value.back()))
    value.remove_suffix(1);
  return value;
}

// What the reference answers: a route's index, or a status.
struct outcome {
  int route = -1;
  int status = 0;
};

outcome reference(const request& rq, sv path) {
  // The path: one segment, which may spell a literal with unreserved escapes.
  sv seg = path.substr(1);
  const bool one_segment = path.size() > 1 && seg.find('/') == sv::npos;
  const bool escaped = path.find('%') != sv::npos;
  bool path_seen = false, other_method = false;
  int taken = -1, best = -1, best_weight = 0, miss = 0;
  bool offered = false;
  for (std::size_t i = 0; i < route_count && one_segment; ++i) {
    const route_model& r = routes[i];
    const bool on_path =
        seg == r.path || (escaped && vtr::uri::decodes_to(seg, r.path, vtr::uri::plus::literal,
                                                          vtr::uri::escapes::unreserved));
    if (!on_path)
      continue;
    path_seen = true;
    if (rq.method != r.method && !(rq.method == "HEAD" && r.method == "GET")) {
      other_method = true;
      continue;
    }
    if (!r.content_type.empty() &&
        (!rq.content_type ||
         !web_fuzz::same_without_case(media_type(*rq.content_type), r.content_type))) {
      if (miss == 0)
        miss = 415;
      continue;
    }
    if (r.accepts.empty()) {
      if (taken < 0)
        taken = static_cast<int>(i);
      continue;
    }
    offered = true;
    const int w = rq.accepts.empty() ? 1000 : web_fuzz::rate(rq.accepts, r.accepts).weight;
    if (w > best_weight) {
      best_weight = w;
      best = static_cast<int>(i);
    }
  }
  if (taken >= 0)
    return {taken, 200};
  if (best >= 0)
    return {best, 200};
  if (offered && miss == 0)
    miss = 406;
  if (miss != 0)
    return {-1, miss};
  if (path_seen && other_method)
    return {-1, 405};
  return {-1, 404};
}

// Every Accept value against every type the table names, and one made from the input.
void check_ratings(const request& rq, sv made_type) {
  std::vector<sv> types;
  for (const route_model& r : routes)
    if (!r.accepts.empty())
      types.push_back(r.accepts);
  types.push_back(made_type);
  for (const sv accept : rq.accepts) {
    std::vector<web::accept_match> all(types.size());
    web::match_accepts(accept, types, all); // every type in one pass, as the router rates
    for (std::size_t k = 0; k < types.size(); ++k) {
      const web::accept_match got = web::match_accept(accept, types[k]);
      const web_fuzz::rating want = web_fuzz::rate({accept}, types[k]);
      check(got.specificity == want.specificity);
      check(got.value == want.weight);
      check(all[k].specificity == got.specificity && all[k].value == got.value);
    }
  }
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string text(reinterpret_cast<const char*>(data), size);
  std::vector<sv> lines;
  for (std::size_t from = 0; from <= text.size();) {
    const std::size_t end = std::min(text.find('\n', from), text.size());
    lines.push_back(sv(text).substr(from, end - from));
    from = end + 1;
  }
  if (lines.size() < 2)
    return 0;
  request rq;
  rq.method = lines[0];
  rq.target = lines[1];
  sv made_type = "text/html";
  for (std::size_t i = 2; i < lines.size() && rq.fields.size() < 8; ++i) {
    const std::size_t colon = lines[i].find(':');
    if (colon == sv::npos) {
      made_type = lines[i]; // a line without a colon names a type to rate
      continue;
    }
    rq.fields.push_back({lines[i].substr(0, colon), lines[i].substr(colon + 1)});
    if (web::equal_without_case(rq.fields.back().name, "accept"))
      rq.accepts.push_back(rq.fields.back().value);
    else if (!rq.content_type && web::equal_without_case(rq.fields.back().name, "content-type"))
      rq.content_type = rq.fields.back().value;
  }
  check_ratings(rq, made_type);

  static std::vector<std::byte> memory(vtr::buffer_pool::memory_required(2048, 1));
  static vtr::buffer_pool pool(memory, 2048, 1);
  static auto* source = new vtr::alloc::testing::test_arenas<1, 1024>();
  static web::router<api> router;

  vtr::http::request_head head{};
  head.method = rq.method;
  head.target = rq.target;
  head.host = "a.example";
  head.fields = rq.fields.data();
  head.field_count = static_cast<std::uint16_t>(rq.fields.size());
  vtr::alloc::owned_arena arena(*source, source->acquire());
  vtr::http::request hrq(head, {}, nullptr, &arena);
  vtr::lease out = pool.try_acquire(vtr::http::response::header_room);
  check(!out.empty());
  vtr::http::response rs(out);
  router(hrq, rs);
  const auto bytes = out.bytes();
  const sv body(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  check(arena.mark().position == 0); // no binding, and no path reaches two leaves

  if (!web::detail::standard_method(rq.method)) {
    check(rs.status == 501);
    return 0;
  }
  // The reference sees origin-form targets without a query.
  if (rq.target.empty() || rq.target.front() != '/' || rq.target.find('?') != sv::npos)
    return 0;
  const outcome want = reference(rq, rq.target);
  if (want.route >= 0) {
    check(rs.status == 200);
    check(body == "a" + std::to_string(want.route));
  } else {
    check(rs.status == want.status);
  }
  return 0;
}
