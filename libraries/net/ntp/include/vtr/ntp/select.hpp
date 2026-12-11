// Source selection, clustering and combining of full NTP (RFC 5905 11.2), sans-I/O.
//
//   select_sources   the intersection algorithm (Marzullo's, as RFC 5905 11.2.1 refines
//                    it): each candidate's correctness interval is its offset plus or
//                    minus its root distance; the smallest interval holding points of a
//                    majority of the candidates is found, allowing f = 0, 1, ... below
//                    half of them to be wrong; a candidate whose offset lies outside it is
//                    a falseticker. Then the cluster algorithm (11.2.2) removes, while
//                    more than `min_survivors` remain, the survivor of largest selection
//                    jitter as long as that exceeds the smallest peer jitter. The system
//                    peer is the survivor of least merit (stratum * MAXDIST + root
//                    distance), and the combined offset (11.2.3) is the survivors'
//                    average weighted by the inverse root distance; the system jitter is
//                    the selection jitter about the system peer combined with its own.
//
// Candidates are the caller's: it fills them for fit associations only (RFC 5905
// 11.2's fit(): reachable, synchronized, root distance below MAXDIST, no loop) and reads
// each one's verdict back. N bounds the candidates; the work is O(N^2) at most.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <vtr/fmath/fmath.hpp>
#include <vtr/ntp/filter.hpp>

namespace vtr::ntp {

struct candidate {
  double offset = 0.0;        // s, the filter's chosen offset (current)
  double jitter = 0.0;        // s, the peer jitter
  double root_distance = 0.0; // s, lambda (RFC 5905 A.5.5.2)
  std::uint8_t stratum = 0;
  // Out: the verdict.
  enum class verdict : std::uint8_t { falseticker, outlier, survivor, system_peer };
  verdict result = verdict::falseticker;
};

struct selection {
  bool ok = false;                   // a majority agreed: offset and jitter are meaningful
  std::size_t truechimers = 0;       // candidates inside the intersection
  std::size_t survivors = 0;         // after clustering
  std::size_t system_peer = 0;       // index into the candidates
  double offset = 0.0, jitter = 0.0; // the combined offset and the system jitter, s
  double selection_jitter = 0.0;     // the survivors' spread about the system peer, s
  double weight_sum = 0.0;           // of the survivors' weights 1 / root distance
  double low = 0.0, high = 0.0;      // the intersection interval, s
};

inline constexpr std::size_t min_survivors = 3; // RFC 5905 NMIN (CMIN in its code)

template <std::size_t N>
constexpr selection select_sources(std::span<candidate> c,
                                   std::size_t min_keep = min_survivors) noexcept {
  selection out;
  const std::size_t n = c.size() < N ? c.size() : N;
  for (std::size_t i = 0; i < n; ++i)
    c[i].result = candidate::verdict::falseticker;
  if (n == 0)
    return out;
  // The 3n endpoints sorted by value; at equal values a lower end before a midpoint
  // before an upper end, so intervals that touch intersect.
  struct endpoint {
    double value;
    int type; // -1 lower, 0 midpoint, +1 upper
  };
  std::array<endpoint, 3 * N> e{};
  for (std::size_t i = 0; i < n; ++i) {
    e[3 * i] = {c[i].offset - c[i].root_distance, -1};
    e[3 * i + 1] = {c[i].offset, 0};
    e[3 * i + 2] = {c[i].offset + c[i].root_distance, +1};
  }
  const std::size_t m = 3 * n;
  for (std::size_t i = 1; i < m; ++i)
    for (std::size_t j = i; j > 0; --j) {
      const bool less = e[j].value < e[j - 1].value ||
                        (e[j].value == e[j - 1].value && e[j].type < e[j - 1].type);
      if (!less)
        break;
      const endpoint t = e[j];
      e[j] = e[j - 1];
      e[j - 1] = t;
    }
  // RFC 5905 A.5.5.1: allow f falsetickers, f below n / 2.
  double low = 0, high = 0;
  bool found_interval = false;
  for (std::size_t allow = 0; 2 * allow < n; ++allow) {
    std::size_t found = 0;
    long chime = 0;
    bool got_low = false, got_high = false;
    for (std::size_t i = 0; i < m; ++i) {
      chime -= e[i].type;
      if (chime >= static_cast<long>(n - allow)) {
        low = e[i].value;
        got_low = true;
        break;
      }
      if (e[i].type == 0)
        ++found;
    }
    chime = 0;
    for (std::size_t i = m; i-- > 0;) {
      chime += e[i].type;
      if (chime >= static_cast<long>(n - allow)) {
        high = e[i].value;
        got_high = true;
        break;
      }
      if (e[i].type == 0)
        ++found;
    }
    if (!got_low || !got_high || found > allow)
      continue;
    if (high >= low) {
      found_interval = true;
      break;
    }
  }
  if (!found_interval)
    return out;
  out.low = low;
  out.high = high;
  // Survivors: offsets inside the intersection.
  std::array<std::size_t, N> s{};
  std::size_t ns = 0;
  for (std::size_t i = 0; i < n; ++i)
    if (c[i].offset >= low && c[i].offset <= high) {
      s[ns++] = i;
      c[i].result = candidate::verdict::survivor;
    }
  out.truechimers = ns;
  if (ns == 0)
    return out;
  // Sorted by merit (RFC 5905 11.2.1: stratum * MAXDIST + root distance).
  const auto merit = [&](std::size_t i) {
    return static_cast<double>(c[i].stratum) * maxdist + c[i].root_distance;
  };
  for (std::size_t i = 1; i < ns; ++i)
    for (std::size_t j = i; j > 0 && merit(s[j]) < merit(s[j - 1]); --j) {
      const std::size_t t = s[j];
      s[j] = s[j - 1];
      s[j - 1] = t;
    }
  // Clustering (RFC 5905 11.2.2).
  while (ns > min_keep) {
    double max_sel = -1.0, min_peer = 1e300;
    std::size_t worst = 0;
    for (std::size_t a = 0; a < ns; ++a) {
      double sum = 0.0;
      for (std::size_t b = 0; b < ns; ++b) {
        const double d = c[s[a]].offset - c[s[b]].offset;
        sum += d * d;
      }
      const double sel = fmath::sqrt(sum / static_cast<double>(ns - 1));
      if (sel > max_sel) {
        max_sel = sel;
        worst = a;
      }
      if (c[s[a]].jitter < min_peer)
        min_peer = c[s[a]].jitter;
    }
    if (max_sel <= min_peer)
      break;
    c[s[worst]].result = candidate::verdict::outlier;
    for (std::size_t k = worst; k + 1 < ns; ++k)
      s[k] = s[k + 1];
    --ns;
  }
  // Combining (RFC 5905 11.2.3).
  const candidate& sys = c[s[0]];
  double wsum = 0.0, osum = 0.0, jsum = 0.0;
  for (std::size_t k = 0; k < ns; ++k) {
    const candidate& x = c[s[k]];
    const double w = 1.0 / (x.root_distance > 1e-9 ? x.root_distance : 1e-9);
    wsum += w;
    osum += w * x.offset;
    const double d = x.offset - sys.offset;
    jsum += w * d * d;
  }
  c[s[0]].result = candidate::verdict::system_peer;
  out.ok = true;
  out.survivors = ns;
  out.system_peer = s[0];
  out.offset = osum / wsum;
  out.weight_sum = wsum;
  out.selection_jitter = fmath::sqrt(jsum / wsum);
  out.jitter = fmath::sqrt(jsum / wsum + sys.jitter * sys.jitter);
  return out;
}

} // namespace vtr::ntp
