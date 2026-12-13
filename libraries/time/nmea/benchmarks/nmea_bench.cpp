// Per-sentence costs on the receiver path: framing a UART stream, splitting a sentence and
// decoding the timing sentences, and writing one of the GPSDO's own.
#include <array>
#include <cstdint>
#include <string_view>
#include <vtr/bench/bench.hpp>
#include <vtr/nmea/nmea.hpp>

using namespace vtr::nmea;

namespace {
// One 1 Hz epoch of the LC99T's standard output (examples of its protocol specification).
constexpr std::string_view epoch =
    "$GNRMC,032753.000,A,3149.333250,N,11706.946888,E,0.028,0.00,200422,,,D,C*2F\r\n"
    "$GNGGA,034221.000,3149.332992,N,11706.946415,E,2,25,0.6,49.3,M,-0.3,M,,*63\r\n"
    "$GPGSV,2,1,07,14,81,191,42,17,55,339,41,03,47,081,38,19,37,308,37,1*68\r\n"
    "$GPGSV,2,2,07,06,35,246,37,01,29,041,37,30,16,205,,,,,,1*5F\r\n"
    "$GNGSA,A,3,02,05,11,20,13,29,,,,,,,1.2,0.7,1.0,1*38\r\n"
    "$GNZDA,051634.000,20,04,2022,,*49\r\n";
constexpr std::string_view ppsdata =
    "$PSTMPPSDATA,1,1,1,0,1,0,0.500000,0,350,305,357,841,0,0,0,10,22667,32,3,15,18,0,0,0,"
    "5.191e-09,65473971.84,26000005.36,4*24\r\n";
} // namespace

BENCHMARK("nmea: frame one epoch (6 sentences, 374 bytes), per epoch", n) {
  basic_framer<256> f;
  for (std::uint64_t i = 0; i < n; ++i) {
    std::string_view in = epoch;
    vtr::bench::do_not_optimize(in);
    const auto k = f.feed_all(in, [](const sentence& s) { vtr::bench::do_not_optimize(s); });
    vtr::bench::do_not_optimize(k);
  }
}

BENCHMARK("nmea: frame, parse and decode RMC", n) {
  basic_framer<256> f;
  const std::string_view line = epoch.substr(0, epoch.find('\n') + 1);
  for (std::uint64_t i = 0; i < n; ++i) {
    std::string_view in = line;
    vtr::bench::do_not_optimize(in);
    f.feed(in);
    const auto r = decode_rmc(*parse(f.current()));
    vtr::bench::do_not_optimize(r);
  }
}

BENCHMARK("nmea: frame, parse and decode $PSTMPPSDATA", n) {
  basic_framer<256> f;
  for (std::uint64_t i = 0; i < n; ++i) {
    std::string_view in = ppsdata;
    vtr::bench::do_not_optimize(in);
    f.feed(in);
    const auto r = decode_pstm_ppsdata(*parse(f.current()));
    vtr::bench::do_not_optimize(r);
  }
}

BENCHMARK("nmea: write a proprietary sentence with five fields", n) {
  std::array<char, standard_max_length> out{};
  std::uint32_t seq = 0;
  for (std::uint64_t i = 0; i < n; ++i) {
    writer w(out);
    w.address("PVTRS")
        .field(seq++)
        .field(utc_time{12, 35, 19, 3, 250})
        .field(decimal{-1234, 3})
        .field('A')
        .field(hex_field{0x5a});
    const auto s = w.finish();
    vtr::bench::do_not_optimize(s);
  }
}

VTR_BENCH_MAIN
