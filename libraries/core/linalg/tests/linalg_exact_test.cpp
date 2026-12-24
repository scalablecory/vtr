// lstsq and nnls against exact answers (small whole numbers, so that every product and
// determinant below is exact in 64 bits), and what both say of data that are not finite.
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vtr/linalg/linalg.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::linalg;

namespace {
using whole = std::int64_t;
constexpr std::size_t rows = 6, unknowns = 3;
using square = std::array<std::array<whole, unknowns>, unknowns>;

// A x = b, A on the left.
struct problem {
  std::array<std::array<whole, unknowns>, rows> left{};
  std::array<whole, rows> right{};
};

// x = numerator / denominator, with denominator 0 when the columns are dependent.
struct fraction {
  std::array<whole, unknowns> numerator{};
  whole denominator = 0;
};

constexpr whole determinant(const square& m, std::size_t n) {
  if (n == 0)
    return 1;
  if (n == 1)
    return m[0][0];
  if (n == 2)
    return m[0][0] * m[1][1] - m[0][1] * m[1][0];
  return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
         m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
         m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

// The normal equations A^T A x = A^T b.
struct normal_equations {
  square gram{};
  std::array<whole, unknowns> rhs{};
  explicit normal_equations(const problem& p) {
    for (std::size_t j = 0; j < unknowns; ++j)
      for (std::size_t i = 0; i < rows; ++i) {
        rhs[j] += p.left[i][j] * p.right[i];
        for (std::size_t k = 0; k < unknowns; ++k)
          gram[j][k] += p.left[i][j] * p.left[i][k];
      }
  }
};

// The least-squares answer with only the columns of `mask`, by Cramer's rule.
fraction solve(const normal_equations& e, unsigned mask) {
  std::array<std::size_t, unknowns> column{};
  std::size_t n = 0;
  for (std::size_t j = 0; j < unknowns; ++j)
    if ((mask >> j & 1u) != 0)
      column[n++] = j;
  square m{};
  for (std::size_t p = 0; p < n; ++p)
    for (std::size_t q = 0; q < n; ++q)
      m[p][q] = e.gram[column[p]][column[q]];
  fraction x;
  x.denominator = determinant(m, n);
  for (std::size_t q = 0; q < n; ++q) {
    square replaced = m;
    for (std::size_t p = 0; p < n; ++p)
      replaced[p][q] = e.rhs[column[p]];
    x.numerator[column[q]] = determinant(replaced, n);
  }
  return x;
}

// Whether x is the best answer without negative values (Kuhn and Tucker's conditions; the
// denominator, a determinant of A^T A's kind, is positive).
bool is_best(const normal_equations& e, unsigned mask, const fraction& x) {
  for (std::size_t j = 0; j < unknowns; ++j) {
    if (x.numerator[j] < 0)
      return false;
    whole gradient = e.rhs[j] * x.denominator;
    for (std::size_t k = 0; k < unknowns; ++k)
      gradient -= e.gram[j][k] * x.numerator[k];
    if ((mask >> j & 1u) == 0 && gradient > 0)
      return false;
  }
  return true;
}

fraction best_without_negatives(const normal_equations& e) {
  for (unsigned mask = 0; mask < 1u << unknowns; ++mask) {
    const fraction x = solve(e, mask);
    if (is_best(e, mask, x))
      return x;
  }
  return {};
}

double furthest(const vector<unknowns>& x, const fraction& exact) {
  double most = 0.0;
  for (std::size_t j = 0; j < unknowns; ++j) {
    const double value =
        static_cast<double>(exact.numerator[j]) / static_cast<double>(exact.denominator);
    most = std::fmax(most, std::fabs(x[j] - value) / (1.0 + std::fabs(value)));
  }
  return most;
}

matrix<rows, unknowns> matrix_of(const problem& p) {
  matrix<rows, unknowns> a;
  for (std::size_t i = 0; i < rows; ++i)
    for (std::size_t j = 0; j < unknowns; ++j)
      a(i, j) = static_cast<double>(p.left[i][j]);
  return a;
}
vector<rows> right_side_of(const problem& p) {
  vector<rows> b;
  for (std::size_t i = 0; i < rows; ++i)
    b[i] = static_cast<double>(p.right[i]);
  return b;
}

struct rng {
  std::uint64_t state;
  whole below(whole n) noexcept {
    std::uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return static_cast<whole>((z ^ (z >> 31)) % static_cast<std::uint64_t>(n));
  }
};

// b fits A exactly, with some unknowns zero, or is unrelated to it.
problem random_problem(rng& r, bool fits) {
  problem p;
  for (auto& row : p.left)
    for (whole& v : row)
      v = r.below(10);
  if (!fits) {
    for (whole& v : p.right)
      v = r.below(30) - 8;
    return p;
  }
  std::array<whole, unknowns> x{};
  for (whole& v : x)
    v = r.below(5) < 2 ? 0 : r.below(9);
  for (std::size_t i = 0; i < rows; ++i)
    for (std::size_t j = 0; j < unknowns; ++j)
      p.right[i] += p.left[i][j] * x[j];
  return p;
}

// Checks nnls and, over all columns, lstsq; false when the columns are dependent.
bool matches_exact(const problem& p) {
  const normal_equations e(p);
  const fraction all = solve(e, (1u << unknowns) - 1);
  if (all.denominator == 0)
    return false;
  const auto a = matrix_of(p);
  const auto b = right_side_of(p);
  const auto any = lstsq(a, b);
  REQUIRE(any.full_rank);
  CHECK(any.finite);
  CHECK(furthest(any.x, all) <= 1e-10);
  const auto no_less = nnls(a, b);
  CHECK(no_less.converged);
  CHECK(no_less.finite);
  for (const double v : no_less.x.a)
    CHECK(v >= 0.0);
  CHECK(furthest(no_less.x, best_without_negatives(e)) <= 1e-10);
  return true;
}

constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

// A line through five points, 3 + 2 t.
struct line {
  matrix<5, 2> left;
  vector<5> right;
  constexpr line() {
    for (std::size_t i = 0; i < 5; ++i) {
      left(i, 0) = 1.0;
      left(i, 1) = static_cast<double>(i);
      right[i] = 3.0 + 2.0 * static_cast<double>(i);
    }
  }
};

template <class Result>
constexpr bool refused(const Result& r) {
  return !r.finite && r.x[0] == 0.0 && r.x[1] == 0.0 && r.residual_norm2 == 0.0;
}
constexpr bool both_refuse(const line& data) {
  const auto any = lstsq(data.left, data.right);
  const auto no_less = nnls(data.left, data.right);
  return refused(any) && !any.full_rank && refused(no_less) && !no_less.converged;
}
} // namespace

TEST_CASE("linalg: lstsq and nnls give the exact answers of whole-number problems") {
  rng r{9};
  int solved = 0;
  for (int i = 0; i < 20000; ++i)
    solved += matches_exact(random_problem(r, i % 2 == 0)) ? 1 : 0;
  CHECK(solved > 19900);
}

TEST_CASE("linalg: nnls drops the column that limits a step, whatever rounding leaves of it") {
  // In each, a step ends at zero for one column and rounding leaves about 1e-17 there.
  const problem problems[] = {
      {{{{8, 2, 2}, {4, 0, 4}, {9, 3, 0}, {5, 5, 8}, {9, 0, 9}, {9, 3, 0}}}, {10, 1, 2, 18, -2, 1}},
      {{{{4, 4, 3}, {8, 5, 5}, {2, 9, 4}, {8, 9, 2}, {5, 5, 0}, {6, 5, 5}}},
       {14, -2, 7, 3, -6, 21}},
      {{{{4, 3, 1}, {7, 4, 1}, {1, 9, 1}, {2, 3, 5}, {1, 2, 4}, {0, 9, 2}}},
       {11, 19, 13, 19, 16, -6}},
      {{{{0, 7, 0}, {2, 4, 4}, {4, 9, 1}, {9, 5, 6}, {8, 1, 6}, {7, 0, 8}}},
       {4, 16, 13, 14, 0, 15}},
  };
  for (const problem& p : problems)
    CHECK(matches_exact(p));
}

namespace {
constexpr double scales[] = {1e-12, 1e-6, 1.0, 1e6, 1e12};

// Every way to put three scales on the columns of p, and each scale on the right side: the
// answers scale with them. When `dependent`, column 2 is a mixture of the others.
void check_scaled(const problem& p, bool dependent) {
  const normal_equations e(p);
  const fraction any = solve(e, 7), no_less = best_without_negatives(e);
  REQUIRE((any.denominator == 0) == dependent);
  for (const double s0 : scales)
    for (const double s1 : scales)
      for (const double s2 : scales)
        for (const double sb : scales) {
          const double s[] = {s0, s1, s2};
          auto a = matrix_of(p);
          auto b = right_side_of(p);
          for (std::size_t i = 0; i < rows; ++i) {
            b[i] *= sb;
            for (std::size_t j = 0; j < unknowns; ++j)
              a(i, j) *= s[j];
          }
          auto all = lstsq(a, b);
          CHECK(all.finite);
          REQUIRE(all.full_rank != dependent);
          if (dependent)
            continue;
          auto positive = nnls(a, b);
          REQUIRE(positive.converged);
          for (std::size_t j = 0; j < unknowns; ++j) {
            all.x[j] *= s[j] / sb;
            positive.x[j] *= s[j] / sb;
          }
          CHECK(furthest(all.x, any) <= 1e-10);
          CHECK(furthest(positive.x, no_less) <= 1e-10);
        }
}
} // namespace

TEST_CASE("linalg: neither a column's unit nor the order of the columns decides the rank") {
  problem p{{{{8, 2, 3}, {4, 0, 4}, {9, 3, 0}, {5, 5, 8}, {9, 0, 9}, {7, 3, 0}}},
            {10, 1, 2, 18, -2, 1}};
  problem mixed = p; // column 2 = column 0 - 2 column 1
  for (std::size_t i = 0; i < rows; ++i)
    mixed.left[i][2] = mixed.left[i][0] - 2 * mixed.left[i][1];
  const std::size_t orders[][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2},
                                   {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
  for (const auto& order : orders) {
    problem first = p, second = mixed;
    for (std::size_t i = 0; i < rows; ++i)
      for (std::size_t j = 0; j < unknowns; ++j) {
        first.left[i][j] = p.left[i][order[j]];
        second.left[i][j] = mixed.left[i][order[j]];
      }
    check_scaled(first, false);
    check_scaled(second, true);
  }
}

TEST_CASE("linalg: a trend over seconds since 1970 is found with its columns in either order") {
  // One reading a second: ones and times differ in one part in a billion.
  for (const std::size_t time : {0u, 1u}) {
    matrix<60, 2> a;
    vector<60> b;
    for (std::size_t i = 0; i < 60; ++i) {
      a(i, time) = 1.79e9 + static_cast<double>(i);
      a(i, 1 - time) = 1.0;
      b[i] = 3.0 + 0.5 * static_cast<double>(i);
    }
    const auto r = lstsq(a, b);
    REQUIRE(r.full_rank);
    CHECK(std::fabs(r.x[time] - 0.5) <= 1e-7);
    // The same time twice, in two units, is one column.
    for (std::size_t i = 0; i < 60; ++i)
      a(i, 1 - time) = 1000.0 * a(i, time);
    CHECK(!lstsq(a, b).full_rank);
  }
}

TEST_CASE("linalg: data that are not finite are named so, not called undetermined") {
  constexpr line good;
  static_assert(lstsq(good.left, good.right).finite && nnls(good.left, good.right).finite);
  for (const double bad : {not_a_number, infinity, -infinity, 1e200}) {
    for (std::size_t i = 0; i < 5; ++i) {
      line in_right;
      in_right.right[i] = bad;
      CHECK(both_refuse(in_right));
      for (std::size_t j = 0; j < 2; ++j) {
        line in_left;
        in_left.left(i, j) = bad;
        CHECK(both_refuse(in_left));
      }
    }
  }
  static_assert([] {
    line data;
    data.right[2] = not_a_number;
    return both_refuse(data);
  }());
  // Finite data keep their own reasons: dependent columns are no fault of the values.
  line same;
  for (std::size_t i = 0; i < 5; ++i)
    same.left(i, 1) = 1.0;
  CHECK(!lstsq(same.left, same.right).full_rank);
  CHECK(lstsq(same.left, same.right).finite);
  for (std::size_t i = 0; i < 5; ++i)
    same.left(i, 1) = 0.0;
  CHECK(!lstsq(same.left, same.right).full_rank);
  CHECK(lstsq(same.left, same.right).finite);
}

TEST_CASE("linalg: an answer that overflows is not finite") {
  // The data are in range, and x, their quotient, is not.
  matrix<2, 1> a;
  vector<2> b;
  a(0, 0) = 1e-150;
  b[0] = 1e150;
  a(1, 0) = 0.0;
  b[1] = 0.0;
  CHECK(lstsq(a, b).full_rank); // 1e300 still is
  CHECK(nnls(a, b).converged);
  a(0, 0) = 1e-160;
  CHECK(!lstsq(a, b).finite);
  CHECK(!nnls(a, b).finite);
}
