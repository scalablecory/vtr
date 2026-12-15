// Fuzzes the text a peer controls on its way to a console: field texts (a request path,
// an SNI, a DNS name) through the escaping, the console line and the record's truncation,
// and arbitrary templates through the template grammar and the substitution. Invariants:
// no escaped output holds a byte below 0x20 or 0x7F; a console line holds none but its
// final newline; a record's texts fit its area; a parsed template's names lie inside it.
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vtr/log/console.hpp>
#include <vtr/log/message.hpp>
#include <vtr/log/record.hpp>
#include <vtr/log/text.hpp>

namespace {

struct checked_out {
  std::size_t bytes = 0;
  std::size_t newlines = 0;
  void write(std::string_view s) noexcept {
    for (const char c : s) {
      const auto b = static_cast<unsigned char>(c);
      if (b == '\n')
        ++newlines;
      else if (b < 0x20 || b == 0x7f)
        __builtin_trap();
    }
    bytes += s.size();
  }
};

constexpr vtr::log::site two_texts =
    vtr::log::site_of<vtr::log::level::info, vtr::log::cat::http, "{method} {path} {n}">;

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view in(reinterpret_cast<const char*>(data), size);

  checked_out escaped;
  vtr::log::write_escaped(escaped, in);
  if (escaped.newlines != 0 || escaped.bytes < size)
    __builtin_trap();

  // The input split in two text fields, as a call site copies them.
  const std::size_t split = size == 0 ? 0 : data[0] % (size + 1);
  vtr::log::record r{};
  r.where = &two_texts;
  vtr::log::detail::put_field(r, 0, in.substr(0, split));
  vtr::log::detail::put_field(r, 1, in.substr(split));
  vtr::log::detail::put_field(r, 2, size);
  if (r.text_used > vtr::log::text_capacity)
    __builtin_trap();
  for (std::size_t i = 0; i < 2; ++i) {
    const vtr::log::field_view f = r.field(i);
    if (f.text.data() + f.text.size() > r.texts + vtr::log::text_capacity)
      __builtin_trap();
  }
  checked_out line;
  vtr::log::console_sink<checked_out&> console(line, {.colors = false, .uptime_origin = {}});
  console.write(r);
  if (line.newlines != 1)
    __builtin_trap();

  // The input as a template: parsed or refused, never read outside itself.
  vtr::log::site s;
  const char* why = nullptr;
  if (vtr::log::detail::parse_template(in, s, &why)) {
    if (s.field_count > vtr::log::max_fields)
      __builtin_trap();
    for (std::size_t i = 0; i < s.field_count; ++i)
      if (s.names[i].offset + s.names[i].length > size || s.names[i].length == 0)
        __builtin_trap();
    s.cat = &vtr::log::cat::app;
    vtr::log::record t{};
    t.where = &s;
    for (std::size_t i = 0; i < s.field_count; ++i)
      vtr::log::detail::put_field(t, i, std::uint64_t{i});
    char buf[256];
    (void)vtr::log::format_message(t, buf);
  } else if (why == nullptr) {
    __builtin_trap();
  }
  return 0;
}
