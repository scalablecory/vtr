// What is in this granola? The label says how much protein, fat, sugar and starch, and fibre
// is in 100 g, and the same is known of what it may be made of.
#include <cstdio>
#include <vtr/linalg/linalg.hpp>

using vtr::linalg::matrix;
using vtr::linalg::vector;

// guide: label
constexpr const char* names[] = {"oats", "almonds", "honey", "raisins"};

constexpr matrix<4, 4> in_one_gram{{
    // oats, almonds, honey, raisins
    0.135, 0.21, 0.004, 0.03, // protein
    0.070, 0.50, 0.000, 0.01, // fat
    0.590, 0.09, 0.820, 0.70, // sugar and starch
    0.100, 0.12, 0.000, 0.05, // fibre
}};

constexpr vector<4> label{{11, 9, 60, 7}}; // in 100 g, in whole grams
// guide: end

void print(const char* how, const vector<4>& grams) {
  std::printf("%s", how);
  for (std::size_t i = 0; i < 4; ++i)
    std::printf("%6.0f g %s", grams[i], names[i]);
  std::puts("");
}

int main() {
  // guide: solve
  const auto any = vtr::linalg::lstsq(in_one_gram, label);
  const auto no_less_than_none = vtr::linalg::nnls(in_one_gram, label);
  if (!any.full_rank || !no_less_than_none.full_rank || !no_less_than_none.converged)
    return std::puts("these labels do not tell"), 1;
  // guide: end
  print("lstsq:", any.x);
  print("nnls: ", no_less_than_none.x);
}
