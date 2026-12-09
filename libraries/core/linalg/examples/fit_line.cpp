// Standalone example: fixed-size linear algebra with no heap. Fits phase = x0 + y t +
// d t^2 / 2 to ten readings by least squares, then solves the same normal equations by
// LDL^T, and finds a non-negative fit with NNLS where an unconstrained fit goes negative.
#include <cstdio>
#include <vtr/linalg/linalg.hpp>

using namespace vtr::linalg;

int main() {
  // Ten phase readings (ns) at t = 0..9 s from x0 = 5, y = 2 ns/s, d = 0.2 ns/s^2, with a
  // little deterministic "noise".
  matrix<10, 3> a;
  vector<10> b;
  for (std::size_t i = 0; i < 10; ++i) {
    const double t = static_cast<double>(i);
    a(i, 0) = 1.0;
    a(i, 1) = t;
    a(i, 2) = t * t / 2;
    b[i] = 5.0 + 2.0 * t + 0.1 * t * t + (i % 2 ? 0.05 : -0.05);
  }
  const auto ls = lstsq(a, b);
  std::printf("QR:    x0 %.4f  y %.4f  d %.4f  (residual^2 %.4f)\n", ls.x[0], ls.x[1], ls.x[2],
              ls.residual_norm2);

  // The normal equations A^T A x = A^T b, solved by LDL^T.
  const auto at = transpose(a);
  ldlt<3> f;
  if (!f.factor(at * a))
    return 1;
  matrix<3, 1> rhs;
  const auto atb = at * b;
  for (std::size_t i = 0; i < 3; ++i)
    rhs(i, 0) = atb[i];
  const auto x = f.solve(rhs);
  std::printf("LDL^T: x0 %.4f  y %.4f  d %.4f\n", x(0, 0), x(1, 0), x(2, 0));

  // Variances must be non-negative: fit b = c0 + c1 t with b falling, so c1 < 0 is
  // refused and NNLS returns c1 = 0.
  matrix<4, 2> a2;
  vector<4> b2;
  for (std::size_t i = 0; i < 4; ++i) {
    a2(i, 0) = 1.0;
    a2(i, 1) = static_cast<double>(i);
    b2[i] = 4.0 - static_cast<double>(i);
  }
  const auto nn = nnls(a2, b2);
  std::printf("NNLS:  c0 %.4f  c1 %.4f  (converged %d)\n", nn.x[0], nn.x[1], nn.converged);
  const bool ok = ls.full_rank && nn.converged && nn.x[1] == 0.0;
  return ok ? 0 : 1;
}
