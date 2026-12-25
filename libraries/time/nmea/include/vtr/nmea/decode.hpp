// decode<gga>(sentence): one framed sentence as the kind that a program wants, in one step.
//
// For a kind that the library does not know, give your struct a static function
// `from(const parsed&)` that returns a `decoded` of it, and decode<yours> uses that.
#pragma once

#include <concepts>
#include <type_traits>

#include <vtr/nmea/fields.hpp>
#include <vtr/nmea/more_sentences.hpp>
#include <vtr/nmea/pstm.hpp>
#include <vtr/nmea/sentences.hpp>

namespace vtr::nmea {

namespace detail {
template <class T>
inline constexpr bool no_decoder = false;

template <class T>
constexpr decoded<T> decode_as(const parsed& p) noexcept {
  if constexpr (requires {
                  { T::from(p) } -> std::same_as<decoded<T>>;
                })
    return T::from(p);
  else if constexpr (std::is_same_v<T, rmc>)
    return decode_rmc(p);
  else if constexpr (std::is_same_v<T, gga>)
    return decode_gga(p);
  else if constexpr (std::is_same_v<T, zda>)
    return decode_zda(p);
  else if constexpr (std::is_same_v<T, gsa>)
    return decode_gsa(p);
  else if constexpr (std::is_same_v<T, gsv>)
    return decode_gsv(p);
  else if constexpr (std::is_same_v<T, gns>)
    return decode_gns(p);
  else if constexpr (std::is_same_v<T, gbs>)
    return decode_gbs(p);
  else if constexpr (std::is_same_v<T, vtg>)
    return decode_vtg(p);
  else if constexpr (std::is_same_v<T, gll>)
    return decode_gll(p);
  else if constexpr (std::is_same_v<T, gst>)
    return decode_gst(p);
  else if constexpr (std::is_same_v<T, txt>)
    return decode_txt(p);
  else if constexpr (std::is_same_v<T, pstm_ppsdata>)
    return decode_pstm_ppsdata(p);
  else if constexpr (std::is_same_v<T, pstm_utc>)
    return decode_pstm_utc(p);
  else if constexpr (std::is_same_v<T, pstm_poshold>)
    return decode_pstm_poshold(p);
  else if constexpr (std::is_same_v<T, pstm_pps_reply>)
    return decode_pstm_pps_reply(p);
  else
    static_assert(no_decoder<T>, "give T a static decoded<T> from(const parsed&)");
}
} // namespace detail

// `framed` as a T, or why it is none: `wrong_sentence` for each of another kind. Views in
// the result are valid as long as the sentence is.
template <class T>
[[nodiscard]] constexpr decoded<T> decode(const sentence& framed) noexcept {
  const auto p = parse(framed);
  if (!p)
    return std::unexpected(p.error());
  return detail::decode_as<T>(*p);
}

} // namespace vtr::nmea
