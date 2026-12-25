// For the programs that snippet_shard.py writes: the colors that a compiler gave a snippet are
// the ones that the studio shows for its link, role for role and bit for bit.
#pragma once

#include <string_view>

#include <vtr/testing/testing.hpp>
#include <vtr/theme/derive.hpp>

#include "../studio/link.hpp"

inline void check_colors(std::string_view link, const vtr::theme::palette& light,
                         const vtr::theme::palette& dark) {
  const auto read = studio::read_link(link);
  REQUIRE(read.has_value());
  const auto shown = vtr::theme::derive(read->what.built());
  const auto check = [](const vtr::theme::palette& compiled, const vtr::theme::palette& page) {
    CHECK(compiled.count > 30);
    CHECK_EQ(compiled.count, page.count);
    int others = 0;
    for (int i = 0; i < compiled.count; ++i)
      others += compiled.who[i] != page.who[i] || compiled.value[i].code != page.value[i].code;
    CHECK_EQ(others, 0);
  };
  check(light, shown[vtr::theme::light]);
  check(dark, shown[vtr::theme::dark]);
}
