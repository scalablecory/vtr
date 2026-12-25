// The coefficients of single.hpp's functions, printed by tests/single_coefficients.py, which
// has their errors. Lowest power first; the scale is in each comment.
#pragma once

#include <cstdint>

namespace vtr::fmath::detail::single {

// (2^f - 1) / f for f from -0.75 to 1, in units of 2^-31.
inline constexpr std::int32_t exp2_quotient[] = {
    1488522236, 515882496, 119194166, 20654775, 2863360, 330789, 32755, 2836, 220, 17};
// (log(1 + f) - f + f^2 / 2) / f^3 for 1 + f from sqrt(1/2) to sqrt(2), in units of 2^-32.
inline constexpr std::int32_t log1p_rest[] = {
    1431655765, -1073741825, 858993494,  -715827610, 613562554,  -536884318, 477410098,
    -429326892, 386505591,   -355854484, 366252856,  -362278857, 194729132};
// sin(pi/2 y) / y and cos(pi/2 y) by z = y^2 from 0 to 1/4, in units of 2^-30.
inline constexpr std::int32_t sine_quotient[] = {1686629713, -693598668, 85569306,
                                                 -5026994,   172260,     -3819};
inline constexpr std::int32_t cosine_by_square[] = {1073741824, -1324675879, 272375559,
                                                    -22401978,  986942,      -26684};
// atan(q) / q by z = q^2 from 0 to 1, in units of 2^-30.
inline constexpr std::int32_t arctangent_quotient[] = {
    1073741824, -357913937, 214748132, -153386442, 119242323, -97164821, 80479767,
    -64662841,  46865169,   -27923726, 12270328,   -3431062,  450142};
// ((1 + f)^(1/3) - 1) / f for f from 0 to 1, in units of 2^-32.
inline constexpr std::int32_t cube_root_quotient[] = {1431655765, -477218569, 265120490, -176729417,
                                                      129431373,  -99697068,  77191700,  -55958775,
                                                      34387250,   -15883022,  4709180,   -656499};

inline constexpr std::uint64_t log2_e = 0xb8aa3b295c17f0bc; // in units of 2^-63
inline constexpr std::int64_t ln2 = 0xb17217f7d1cf7a;       // in units of 2^-56
inline constexpr std::uint64_t pi = 0x6487ed5110b4611a;     // in units of 2^-61
inline constexpr std::uint32_t two_over_pi = 0xa2f9836e;    // in units of 2^-32
inline constexpr std::uint32_t cube_roots_of_1_2_4[] = {    // in units of 2^-31
    0x80000000, 0xa14517cc, 0xcb2ff52a};
// 32 zero bits, then the bits of 2/pi after its point.
inline constexpr std::uint32_t two_over_pi_bits[] = {
    0, 0xa2f9836e, 0x4e441529, 0xfc2757d1, 0xf534ddc0, 0xdb629599, 0x3c439041, 0xfe5163ab};

} // namespace vtr::fmath::detail::single
