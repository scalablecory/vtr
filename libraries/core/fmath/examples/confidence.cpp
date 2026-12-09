// Standalone example: the freestanding math a stability report needs, without libm. A
// measured Allan deviation with a given number of degrees of freedom gets its 68% and 95%
// confidence intervals from the chi-squared quantiles.
#include <cstdio>
#include <initializer_list>
#include <vtr/fmath/fmath.hpp>

namespace f = vtr::fmath;

int main() {
  const double adev = 3.2e-12; // a measured deviation
  const double edf = 17.0;     // its equivalent degrees of freedom
  const double avar = adev * adev;
  int bad = 0;
  for (const double level : {0.683, 0.95}) {
    const double alpha = 1 - level;
    const double lo = f::sqrt(edf * avar / f::chi2_quantile(1 - alpha / 2, edf));
    const double hi = f::sqrt(edf * avar / f::chi2_quantile(alpha / 2, edf));
    std::printf("%4.1f%% interval: [%.3g, %.3g]\n", 100 * level, lo, hi);
    bad += !(lo < adev && adev < hi);
  }
  // The quantile and the distribution function are inverses.
  const double x = f::chi2_quantile(0.975, edf);
  std::printf("chi2_cdf(chi2_quantile(0.975, %g)) = %.15f\n", edf, f::chi2_cdf(x, edf));
  bad += f::fabs(f::chi2_cdf(x, edf) - 0.975) > 1e-12;
  // exp, log and the normal quantile at the 1-sigma point.
  std::printf("exp(log(2)) = %.17g, normal_quantile(0.8413447) = %.6f\n", f::exp(f::log(2.0)),
              f::normal_quantile(0.8413447460685429));
  return bad;
}
