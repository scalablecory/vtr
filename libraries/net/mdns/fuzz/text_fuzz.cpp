// Fuzzes what a stranger's text and name are read with: text_entries.hpp and shown_text.hpp.
// Whatever the bytes are, each key is found, once, with the value that the walk gives it, and
// what is written to be shown is UTF-8 that steers no display.
//
// Input: the data of a TXT record.
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <string_view>
#include <vtr/mdns/shown_text.hpp>
#include <vtr/mdns/text_entries.hpp>

using namespace vtr;

namespace {
void require(bool holds) noexcept {
  if (!holds)
    std::abort();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size > 1300) // the walk's time grows with the square of the number of entries
    return 0;
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  std::size_t strings = 0, covered = 0;
  mdns::each_string(text, [&](std::string_view each) {
    ++strings;
    covered += 1 + each.size();
    return true;
  });
  require(covered == size);
  std::size_t entries = 0;
  mdns::each_entry(text, [&](const mdns::text_entry& entry) {
    ++entries;
    require(!entry.key.empty() && entry.key.find('=') == std::string_view::npos);
    require(entry.has_value || entry.value.empty());
    const auto found = mdns::entry_of(text, entry.key);
    require(found && found->key.data() == entry.key.data() && found->value == entry.value);
  });
  require(entries <= strings);

  const auto out = std::make_unique<char[]>(size); // never longer than what it was
  const std::size_t shown = mdns::shown_text({data, size}, out.get());
  require(shown <= size);
  std::span<const std::uint8_t> rest(reinterpret_cast<const std::uint8_t*>(out.get()), shown);
  while (!rest.empty()) {
    const auto c = mdns::detail::utf8_at(rest);
    require(c.size != 0 && !mdns::steers_display(c.code));
    rest = rest.subspan(c.size);
  }
  return 0;
}
