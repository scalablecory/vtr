// Standalone example: the GPSDO firmware's receiver path. UART reads arrive in arbitrary
// pieces; the framer finds the sentences, the decoders take the time, the fix and the PPS
// data from them, and the writer forwards a sentence of the GPSDO's own.
#include <array>
#include <cstdio>
#include <string_view>
#include <vtr/nmea/nmea.hpp>

using namespace vtr::nmea;
using namespace std::string_view_literals;

int main() {
  // An LC99T epoch (examples from its protocol specification), with line noise in front.
  constexpr std::string_view uart =
      "\x00\xff noise "
      "$GNRMC,032753.000,A,3149.333250,N,11706.946888,E,0.028,0.00,200422,,,D,C*2F\r\n"
      "$GNZDA,051634.000,20,04,2022,,*49\r\n"
      "$PSTMPPSDATA,1,1,1,0,1,0,0.500000,0,350,305,357,841,0,0,0,10,22667,32,3,15,18,0,0,0,"
      "5.191e-09,65473971.84,26000005.36,4*24\r\n"sv; // sv: the NUL is data

  basic_framer<256> framer; // PSTM sentences exceed 82 characters
  int found = 0;
  // Feed in 7-byte reads, as a UART driver might deliver them.
  for (std::size_t at = 0; at < uart.size(); at += 7) {
    std::string_view read = uart.substr(at, 7);
    while (!read.empty()) {
      const feed_result r = framer.feed(read);
      read.remove_prefix(r.consumed);
      if (r.what != event::sentence)
        continue;
      const auto p = parse(framer.current());
      if (!p)
        continue;
      ++found;
      if (const auto rmc = decode_rmc(*p)) {
        const civil_date d = rmc->date->in_century_from(2000);
        std::printf("RMC %04u-%02u-%02u %02u:%02u:%02u.%03u fix %s\n", unsigned{d.year},
                    unsigned{d.month}, unsigned{d.day}, unsigned{rmc->time->hour},
                    unsigned{rmc->time->minute}, unsigned{rmc->time->second},
                    unsigned{rmc->time->nanoseconds() / 1'000'000u}, rmc->fix_ok() ? "ok" : "no");
      } else if (const auto zda = decode_zda(*p)) {
        std::printf("ZDA %04u-%02u-%02u (full year)\n", unsigned{zda->date->year},
                    unsigned{zda->date->month}, unsigned{zda->date->day});
      } else if (const auto pps = decode_pstm_ppsdata(*p)) {
        std::printf("PPSDATA ref second %u, valid %u, quantization error %lld fs\n",
                    unsigned{*pps->ref_second}, unsigned{*pps->pps_valid},
                    static_cast<long long>(*pps->quantization_error_s->at_scale(15)));
      }
    }
  }
  std::printf("sentences %llu, garbage bytes %llu\n",
              static_cast<unsigned long long>(framer.counters().sentences),
              static_cast<unsigned long long>(framer.counters().garbage_bytes));

  // A sentence of the GPSDO's own: a status with a sequence number and a phase error.
  std::array<char, standard_max_length> out{};
  writer w(out);
  w.address("PVTRS").field(42u).field(decimal{-1234, 3}).field('L');
  const auto line = w.finish();
  if (!line)
    return 1;
  std::printf("%.*s", static_cast<int>(line->size()), line->data());
  return found == 3 ? 0 : 1;
}
