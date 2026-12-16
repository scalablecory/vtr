// Matching a request against a table: code generated from the table's trie (table.hpp),
// one function per node, instantiated on the node's index.
//
// A node splits the next segment off the path and tries, in order: its literal edges
// (compared by length and bytes against constants; a segment holding an escape also as it
// decodes, without a copy, where only an escape of an unreserved character matches its
// character: RFC 3986 2.2, 6.2.2.2), then each capture kind it has (its syntax checked on the raw
// segment, which is kept for binding), then the catch-all routes hung on it. At the end of
// the path it tries the routes that end there. A branch whose routes take nothing (a
// deeper path, another method, a predicate that refuses) falls through to the next, and
// what each refusal says (the methods for Allow, a predicate's status) is kept in the
// state for the answer when no route takes the request.
//
// When a route takes the request the matcher calls `sink.template take<I>(state)`, I being
// the route's index, and returns true. The sink binds the handler's parameters, then calls
// a plain handler there, or builds a coroutine handler's task, which the server awaits
// from one site after the router returns.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/http/parser.hpp>
#include <vtr/uri/percent.hpp>
#include <vtr/web/detail/table.hpp>
#include <vtr/web/negotiate.hpp>

namespace vtr::web::detail {

// A constant without capitals (a field name, a media type, a host: the predicates' checks
// refuse a capital), as a template argument: its bytes in 8-byte words, the last one
// zero-filled, and in `fold` 0x20 in each letter's byte. A capital in it is a compile
// error.
template <std::size_t N>
struct lower_text {
  static constexpr std::size_t size = N;
  static constexpr std::size_t words = N == 0 ? 1 : (N + 7) / 8;
  std::uint64_t word[words]{};
  std::uint64_t fold[words]{};
  consteval explicit lower_text(std::string_view text) {
    for (std::size_t w = 0; w * 8 < N; ++w) {
      char bytes[8]{}, folds[8]{};
      for (std::size_t i = 0; i < 8 && w * 8 + i < N; ++i) {
        const char c = text[w * 8 + i];
        if (c >= 'A' && c <= 'Z')
          throw "web: a constant compared without case is written without capitals";
        bytes[i] = c;
        folds[i] = c >= 'a' && c <= 'z' ? 0x20 : 0;
      }
      word[w] = std::bit_cast<std::uint64_t>(bytes);
      fold[w] = std::bit_cast<std::uint64_t>(folds);
    }
  }
};

// Whether `text` is `Lower` without case, a word at a time: each word loaded (the last
// one's bytes only), the case bit set in its letters' bytes, and compared. Exact, since a
// letter's byte with 0x20 set is that letter only for the letter and its capital.
template <auto Lower>
inline bool equals_lower(std::string_view text) noexcept {
  constexpr std::size_t N = Lower.size;
  if (text.size() != N)
    return false;
  return [&]<std::size_t... W>(std::index_sequence<W...>) VTR_WEB_FOLD {
    return ([&] VTR_WEB_FOLD {
      constexpr std::size_t bytes = N - W * 8 < 8 ? N - W * 8 : 8;
      std::uint64_t loaded = 0;
      std::memcpy(&loaded, text.data() + W * 8, bytes);
      return (loaded | Lower.fold[W]) == Lower.word[W];
    }() && ...);
  }(std::make_index_sequence<(N + 7) / 8>{});
}

// The host of a Host value or authority, without its port ("[::1]:80" gives "[::1]").
inline std::string_view host_without_port(std::string_view host) noexcept {
  if (!host.empty() && host.front() == '[') {
    const std::size_t close = host.find(']');
    return close == std::string_view::npos ? host : host.substr(0, close + 1);
  }
  return host.substr(0, host.find(':'));
}

// What matching one request keeps: the captured raw segments by depth, the values the
// predicates read (each field and parameter read once), and what the refusals said.
template <class T>
struct match_state {
  static constexpr std::size_t fields = T::fields.size;
  static constexpr std::size_t queries = T::queries.size;

  const http::request_head* head = nullptr;
  std::string_view caps[T::tree.max_depth == 0 ? 1 : T::tree.max_depth]{};
  std::string_view rest;                               // a catch-all's raw text
  std::string_view field[fields == 0 ? 1 : fields]{};  // first value of each predicate field
  std::uint8_t field_seen[fields == 0 ? 1 : fields]{}; // occurrences, up to 2
  std::string_view query[queries == 0 ? 1 : queries]{};
  bool query_seen[queries == 0 ? 1 : queries]{};
  std::uint32_t allow = 0;    // Allow bits (1 << method id) of routes refused for their method
  std::uint16_t miss = 0;     // the first refusing predicate's status, 0 if none refused
  std::uint8_t method = 0xff; // the request's method id, 0xff when no route names it
  bool escaped = false;       // the path holds a '%'
};

// The media types of a negotiated group's accepts predicates, in declaration order, and
// each route's place among them (by its index in the group). A named type, not a lambda's
// local class: GCC 14 fails (an internal error) on a fold lambda that captures a
// reference to a constexpr object of a local class.
template <std::size_t Count>
struct accept_group {
  std::string_view types[Count]{};
  std::size_t slot[Count]{};
  std::size_t size = 0;
};

template <class T>
struct matcher {
  using state = match_state<T>;
  static constexpr const auto& tree = T::tree;

  // The id of `m` among the table's methods, or 0xff.
  static std::uint8_t method_id(std::string_view m) noexcept {
    std::uint8_t id = 0xff;
    [&]<std::size_t... I>(std::index_sequence<I...>) VTR_WEB_FOLD {
      (void)((m.size() == T::methods.at[I].size() &&
                      std::memcmp(m.data(), T::methods.at[I].data(), T::methods.at[I].size()) == 0
                  ? (id = static_cast<std::uint8_t>(I), true)
                  : false) ||
             ...);
    }(std::make_index_sequence<T::methods.size>{});
    return id;
  }

  // The name of the table's field I, for equals_lower.
  template <std::size_t I>
  static constexpr auto field_text = lower_text<T::fields.at[I].size()>(T::fields.at[I]);

  // Reads the fields the predicates test, in one pass: the first value of each, and
  // whether it repeats. Compiled only when some predicate reads a field.
  static void read_fields(state& s, const http::request_head& h) noexcept {
    for (const http::field& f : h.all_fields())
      [&]<std::size_t... I>(std::index_sequence<I...>) VTR_WEB_FOLD {
        (void)((equals_lower<field_text<I>>(f.name)
                    ? (s.field_seen[I] == 0 ? (s.field[I] = f.value, s.field_seen[I] = 1)
                                            : (s.field_seen[I] = 2),
                       true)
                    : false) ||
               ...);
      }(std::make_index_sequence<T::fields.size>{});
  }

  // Reads the query parameters the predicates test, in one pass: the raw value of the
  // first parameter of each name (compared as it decodes).
  static void read_query(state& s, std::string_view query) noexcept {
    for (const uri::query_param p : uri::query_params(query))
      [&]<std::size_t... I>(std::index_sequence<I...>) VTR_WEB_FOLD {
        (void)((!s.query_seen[I] && uri::decodes_to(p.name, T::queries.at[I], uri::plus::space)
                    ? (s.query[I] = p.has_value ? p.value : std::string_view{},
                       s.query_seen[I] = true)
                    : false) ||
               ...);
      }(std::make_index_sequence<T::queries.size>{});
  }

  // Matches `path` (empty, or starting with '/'): true when a route took the request.
  template <class Sink>
  static bool match(state& s, Sink& sink, std::string_view path) {
    return node<0>(s, sink, path);
  }

private:
  template <std::size_t E>
  static bool literal_is(const state& s, std::string_view seg) noexcept {
    static constexpr std::string_view lit = tree.edges[E].text;
    if (seg.size() == lit.size() && std::memcmp(seg.data(), lit.data(), lit.size()) == 0)
      return true;
    return s.escaped && uri::decodes_to(seg, lit, uri::plus::literal, uri::escapes::unreserved);
  }

  template <std::size_t N, std::size_t K, class Sink>
  static bool capture(state& s, Sink& sink, std::string_view seg, std::string_view next) {
    static constexpr std::uint16_t child = tree.nodes[N].child[K];
    if constexpr (child == no_node) {
      return false;
    } else {
      constexpr auto kind = static_cast<seg_kind>(K + static_cast<std::size_t>(seg_kind::digits));
      if (!syntax_ok(kind, seg))
        return false;
      s.caps[tree.nodes[N].depth] = seg;
      return node<child>(s, sink, next);
    }
  }

  template <std::size_t N, class Sink>
  static bool node(state& s, Sink& sink, std::string_view rest) {
    static constexpr trie_node nd = tree.nodes[N];
    if (rest.empty())
      return choose<nd.first_end, nd.end_count>(s, sink);
    if constexpr (N == 0 && nd.end_count > 0) {
      if (rest.size() == 1 && choose<nd.first_end, nd.end_count>(s, sink)) // "/"
        return true;
    }
    constexpr bool captures = nd.child[0] != no_node || nd.child[1] != no_node ||
                              nd.child[2] != no_node || nd.child[3] != no_node;
    if constexpr (nd.edge_count == 0 && !captures && nd.rest_count == 0) {
      return false;
    } else {
      const std::string_view after = rest.substr(1); // past the '/'
      const std::size_t slash = std::min(after.find('/'), after.size());
      const std::string_view seg = after.substr(0, slash);
      const std::string_view next = after.substr(slash);
      if constexpr (nd.edge_count > 0) {
        bool taken = false;
        const bool hit = [&]<std::size_t... E>(std::index_sequence<E...>) VTR_WEB_FOLD {
          return ((literal_is<nd.first_edge + E>(s, seg)
                       ? (taken = node<tree.edges[nd.first_edge + E].child>(s, sink, next), true)
                       : false) ||
                  ...);
        }(std::make_index_sequence<nd.edge_count>{});
        if (hit && taken)
          return true;
      }
      if constexpr (captures) {
        if (capture<N, 0>(s, sink, seg, next) || capture<N, 1>(s, sink, seg, next) ||
            capture<N, 2>(s, sink, seg, next) || capture<N, 3>(s, sink, seg, next))
          return true;
      }
      if constexpr (nd.rest_count > 0) {
        s.rest = after;
        return choose<nd.first_rest, nd.rest_count>(s, sink);
      }
      return false;
    }
  }

  // Whether the routes T.tree.ids[First, First + Count) hold a HEAD route, or a route with
  // an accepts predicate.
  template <std::size_t First, std::size_t Count>
  static constexpr bool has_head = [] {
    for (std::size_t k = First; k < First + Count; ++k)
      if (T::infos[tree.ids[k]].method == "HEAD")
        return true;
    return false;
  }();
  template <std::size_t First, std::size_t Count>
  static constexpr bool negotiates = [] {
    for (std::size_t k = First; k < First + Count; ++k)
      if (T::infos[tree.ids[k]].accept >= 0)
        return true;
    return false;
  }();

  // Whether route I takes the request's method; a GET route takes HEAD too unless a HEAD
  // route is beside it.
  template <std::size_t I, bool HeadBeside>
  static bool method_ok(state& s) noexcept {
    static constexpr std::size_t id = T::methods.find(T::infos[I].method);
    static constexpr bool also_head = id == T::get_id && !HeadBeside;
    if (s.method == id || (also_head && s.method == T::head_id))
      return true;
    s.allow |= (std::uint32_t{1} << id) | (id == T::get_id ? std::uint32_t{1} << T::head_id : 0);
    return false;
  }

  template <std::size_t I, std::size_t P>
  static bool predicate_ok(const state& s) noexcept {
    static constexpr predicate_info pred = T::infos[I].preds[P];
    if constexpr (pred.kind == predicate_kind::accepts) {
      return true; // negotiated by choose
    } else if constexpr (pred.kind == predicate_kind::host) {
      return equals_lower<lower_text<pred.value.size()>(pred.value)>(
          host_without_port(s.head->host));
    } else if constexpr (pred.kind == predicate_kind::query) {
      static constexpr std::size_t slot = T::queries.find(pred.name);
      return s.query_seen[slot] && uri::decodes_to(s.query[slot], pred.value, uri::plus::space);
    } else {
      static constexpr std::size_t slot = T::fields.find(pred.name);
      if (s.field_seen[slot] == 0)
        return false;
      if constexpr (pred.kind == predicate_kind::content_type)
        return equals_lower<lower_text<pred.value.size()>(pred.value)>(
            media_type_of(s.field[slot]));
      else
        return s.field[slot] == pred.value;
    }
  }

  // Whether route I's predicates, its accepts aside, pass; the first refusal's status is
  // kept for the answer.
  template <std::size_t I>
  static bool predicates_ok(state& s) noexcept {
    return [&]<std::size_t... P>(std::index_sequence<P...>) VTR_WEB_FOLD {
      bool ok = true;
      (void)((predicate_ok<I, P>(s) ||
              (ok = false, s.miss = s.miss ? s.miss : T::infos[I].preds[P].fail, false)) &&
             ...);
      return ok;
    }(std::make_index_sequence<T::infos[I].npreds>{});
  }

  // The accepts types of the routes T.tree.ids[First, First + Count).
  template <std::size_t First, std::size_t Count>
  static constexpr accept_group<Count> group = [] {
    accept_group<Count> out{};
    for (std::size_t k = 0; k < Count; ++k) {
      const route_info& info = T::infos[tree.ids[First + k]];
      if (info.accept >= 0) {
        out.slot[k] = out.size;
        out.types[out.size++] = info.preds[info.accept].value;
      }
    }
    return out;
  }();
  // Its types alone, the only part of it a request reads.
  template <std::size_t First, std::size_t Count>
  static constexpr auto group_types = [] {
    std::array<std::string_view, group<First, Count>.size> out{};
    for (std::size_t k = 0; k < out.size(); ++k)
      out[k] = group<First, Count>.types[k];
    return out;
  }();

  // The weights the request's Accept gives `types` (into `out`, one each), each Accept
  // value parsed once for all of them: full without an Accept field; over every Accept
  // field when it repeats (a list may be split across lines, RFC 9110 5.3).
  template <std::size_t N>
  static void accept_weights_of(const state& s, std::span<const std::string_view, N> types,
                                weight (&out)[N]) noexcept {
    static constexpr std::size_t slot = T::fields.find("accept");
    if (s.field_seen[slot] == 0) {
      for (weight& w : out)
        w = full_weight;
      return;
    }
    accept_match best[N]{};
    if (s.field_seen[slot] == 1) {
      match_accepts(s.field[slot], types, best);
    } else {
      for (const http::field& f : s.head->all_fields())
        if (equals_lower<lower_text<6>("accept")>(f.name))
          match_accepts(f.value, types, best); // a more specific range replaces a rating
    }
    for (std::size_t k = 0; k < N; ++k)
      out[k] = best[k].value;
  }

  template <std::size_t I, bool HeadBeside, class Sink>
  static bool try_route(state& s, Sink& sink) {
    if (!method_ok<I, HeadBeside>(s) || !predicates_ok<I>(s))
      return false;
    sink.template take<I>(s);
    return true;
  }

  // Tries the routes T.tree.ids[First, First + Count), in declaration order: the first
  // that takes the request wins, except that routes with an accepts predicate are
  // negotiated (the highest weight, the first declared among equals; none acceptable is
  // 406).
  template <std::size_t First, std::size_t Count, class Sink>
  static bool choose(state& s, Sink& sink) {
    if constexpr (Count == 0) {
      return false;
    } else if constexpr (!negotiates<First, Count>) {
      return [&]<std::size_t... K>(std::index_sequence<K...>) VTR_WEB_FOLD {
        return (try_route<tree.ids[First + K], has_head<First, Count>>(s, sink) || ...);
      }(std::make_index_sequence<Count>{});
    } else {
      constexpr bool head_beside = has_head<First, Count>;
      constexpr std::size_t types = group<First, Count>.size;
      std::size_t best = Count;
      weight best_weight = 0;
      bool offered = false;
      weight weights[types]{}; // rated once, when the first candidate is offered
      const bool taken = [&]<std::size_t... K>(std::index_sequence<K...>) VTR_WEB_FOLD {
        return ([&] VTR_WEB_FOLD {
          constexpr std::size_t i = tree.ids[First + K];
          if constexpr (T::infos[i].accept < 0) {
            return try_route<i, head_beside>(s, sink);
          } else {
            if (!method_ok<i, head_beside>(s) || !predicates_ok<i>(s))
              return false;
            if (!offered)
              accept_weights_of(s, std::span(group_types<First, Count>), weights);
            offered = true;
            constexpr std::size_t at = group<First, Count>.slot[K];
            const weight w = weights[at];
            if (w > best_weight) {
              best_weight = w;
              best = K;
            }
            return false;
          }
        }() || ...);
      }(std::make_index_sequence<Count>{});
      if (taken)
        return true;
      if (best != Count) {
        [&]<std::size_t... K>(std::index_sequence<K...>) VTR_WEB_FOLD {
          (void)(([&] VTR_WEB_FOLD {
                   constexpr std::size_t i = tree.ids[First + K];
                   if constexpr (T::infos[i].accept >= 0) {
                     if (best == K) {
                       sink.template take<i>(s);
                       return true;
                     }
                   }
                   return false;
                 }()) ||
                 ...);
        }(std::make_index_sequence<Count>{});
        return true;
      }
      if (offered && s.miss == 0)
        s.miss = 406;
      return false;
    }
  }
};

} // namespace vtr::web::detail
