#include <vtr/gain_curve/compression.hpp>
int main() { return vtr::gain_curve::reduction({}, -12).has_value() ? 0 : 1; }
