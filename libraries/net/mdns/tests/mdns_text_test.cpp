// The entries of a service's text (vtr/mdns/text_entries.hpp; RFC 6763 6.3 to 6.5), read from
// copies of exactly their size, so that a read past the end is seen.
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vtr/mdns/text_entries.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace std::string_view_literals;

namespace {

struct exact {
  std::unique_ptr<char[]> bytes;
  std::size_t size;
  explicit exact(std::string_view text) : bytes(new char[text.size()]), size(text.size()) {
    if (size != 0)
      std::memcpy(bytes.get(), text.data(), size);
  }
  [[nodiscard]] std::string_view view() const { return {bytes.get(), size}; }
};

// "(none)", "(there)" for one without a value, or the value in quotation marks.
std::string value(std::string_view text, std::string_view key) {
  const exact copy(text);
  const auto entry = mdns::entry_of(copy.view(), key);
  if (!entry)
    return "(none)";
  if (!entry->has_value)
    return "(there)";
  return "\"" + std::string(entry->value) + "\"";
}
std::string all(std::string_view text) {
  const exact copy(text);
  std::string out;
  mdns::each_entry(copy.view(), [&](const mdns::text_entry& e) {
    out += std::string(e.key) + (e.has_value ? "=" + std::string(e.value) : "") + ";";
  });
  return out;
}

} // namespace

TEST_CASE("mdns-text: a value is found by its key, in upper or lower case") {
  constexpr auto text = "\x08ty=Laser\x0crp=ipp/print"sv;
  CHECK_EQ(value(text, "ty"), "\"Laser\"");
  CHECK_EQ(value(text, "TY"), "\"Laser\"");
  CHECK_EQ(value(text, "rp"), "\"ipp/print\"");
  CHECK_EQ(value(text, "t"), "(none)");
  CHECK_EQ(value(text, "tyr"), "(none)");
  CHECK_EQ(value("\x04[A=1"sv, "{a"), "(none)"); // letters alone have two cases
  CHECK_EQ(value("\x03Z=1"sv, "z"), "\"1\"");
}

TEST_CASE("mdns-text: an entry can have no value, an empty one, and one with a '='") {
  constexpr auto text = "\x06"
                        "Duplex\x05note=\x05"
                        "a=b=c"sv;
  CHECK_EQ(value(text, "duplex"), "(there)");
  CHECK_EQ(value(text, "note"), "\"\"");
  CHECK_EQ(value(text, "a"), "\"b=c\"");
  CHECK_EQ(all(text), "Duplex;note=;a=b=c;");
}

TEST_CASE("mdns-text: of two entries with one key the first counts (6.4)") {
  constexpr auto text = "\x03"
                        "a=1\x03"
                        "A=2\x01"
                        "a\x03"
                        "b=3"sv;
  CHECK_EQ(value(text, "A"), "\"1\"");
  CHECK_EQ(all(text), "a=1;b=3;");
}

TEST_CASE("mdns-text: a string without a key, or with one that is none, is passed over (6.4)") {
  CHECK_EQ(all("\x02=1\x00\x03\x1f=1\x03\x7f=1\x04\xc3\xbc=1\x03 =1\x03~=1"sv), " =1;~=1;");
  CHECK_EQ(value("\x02=1"sv, ""), "(none)");
}

TEST_CASE("mdns-text: no text, an empty string and one cut short are read as far as they go "
          "(6.1)") {
  CHECK_EQ(all(""sv), "");
  CHECK_EQ(all("\x00"sv), "");
  CHECK_EQ(all("\x05"sv), "");
  CHECK_EQ(all("\xff"
               "a=1"sv),
           "a=1;");
  CHECK_EQ(all("\x03"
               "a=1\x05"
               "b=2"sv),
           "a=1;b=2;");
}

TEST_CASE("mdns-text: whoever has seen enough is not shown the rest") {
  int seen = 0;
  mdns::each_string("\x01"
                    "a\x01"
                    "b\x01"
                    "c"sv,
                    [&](std::string_view) { return ++seen < 2; });
  CHECK_EQ(seen, 2);
}
