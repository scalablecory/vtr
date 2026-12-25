// Fuzzes the hosts file's reader on arbitrary text. The first line is the name that is looked
// for, the rest the file. What it says must hold together: addresses exactly with `ok`, no
// address twice, the same in capitals and with a dot at the end, no_such_name for both families
// or for neither, a line of our own at the end is found, and a long text's table
// (hosts_table.hpp) says the same.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/dns/hosts.hpp>
#include <vtr/dns/hosts_table.hpp>

namespace {

using namespace vtr;

void must(bool holds) {
  if (!holds)
    __builtin_trap();
}

bool same(const dns::result& a, const dns::result& b) {
  return a.code == b.code && a.count == b.count && a.addresses == b.addresses;
}

// The table of a long text says what the plain search says of it. The text is made long by
// comments, and put where the first step ends in its middle.
void same_in_a_table(std::string_view name, const std::string& text) {
  if (name.size() > 255) // the table knows none so long, and a host_text holds none
    return;
  const std::size_t half = std::min(text.size() / 2, dns::hosts_table::step_bytes - 2);
  const std::string whole = std::string(dns::hosts_table::step_bytes - 1 - half, '#') + '\n' + text;
  dns::hosts_table table(whole, random::key{1, 2});
  while (!table.ready())
    table.step();
  for (const dns::family kind : {dns::family::ipv4, dns::family::ipv6})
    must(same(dns::find_in_hosts(whole, name, kind), table.find(name, kind)));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view input(reinterpret_cast<const char*>(data), size);
  const std::string_view name = input.substr(0, input.find('\n'));
  // Of exactly its size, so that a read past the end is one past an allocation.
  const std::string text(input.substr(std::min(name.size() + 1, input.size())));

  dns::status codes[2];
  for (const dns::family kind : {dns::family::ipv4, dns::family::ipv6}) {
    const dns::result found = dns::find_in_hosts(text, name, kind);
    codes[static_cast<int>(kind)] = found.code;
    must(found.count <= dns::max_addresses);
    must((found.count != 0) == (found.code == dns::status::ok));
    must(found.code == dns::status::ok || found.code == dns::status::no_data ||
         found.code == dns::status::no_such_name);
    for (std::size_t i = 0; i < found.count; ++i)
      for (std::size_t j = 0; j < i; ++j)
        must(found.addresses[i] != found.addresses[j]);

    std::string other(name);
    for (char& c : other)
      if (c >= 'a' && c <= 'z')
        c = static_cast<char>(c - 'a' + 'A');
    must(same(found, dns::find_in_hosts(text, other, kind)));
    if (!name.empty() && !name.ends_with('.'))
      must(same(found, dns::find_in_hosts(text, other + ".", kind)));

    const std::string more = text + "\n192.0.2.7 own.test\n2001:db8::7 own.test";
    must(dns::find_in_hosts(more, "own.test", kind).code == dns::status::ok);

    const auto known = dns::known_here(name, kind, text, time::instant{});
    if (known)
      must(known->from_cache && (known->count != 0) == (known->code == dns::status::ok));
  }
  must((codes[0] == dns::status::no_such_name) == (codes[1] == dns::status::no_such_name));
  same_in_a_table(name, text);
  return 0;
}
