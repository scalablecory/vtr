// A resolver whose names a test makes up, for a program that takes one beside its network:
//
//   net::testing::made_up_names names(net.loop(), {{"lab.example", loopback},
//                                                  {"dead.example", {}, dns::status::timed_out}});
//   auto lab = co_await net::connect(net, names, "lab.example", port);
//
// A name that is not in the table does not exist. Nobody is asked, and no time passes, but for
// a name that `hangs`: its lookup ends when it is told to stop, or after an hour.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::testing {

// The table, and the names that were asked for.
class made_up_names {
public:
  // One name, and what a lookup of it gives: the address, for its own family, or `ends_as`.
  struct entry {
    std::string name;
    io::ipv6_address address{}; // an IPv4 one mapped
    dns::status ends_as = dns::status::ok;
    bool hangs = false;
  };
  made_up_names(exec::executor& loop, std::initializer_list<entry> known)
      : loop_(&loop), known_(known) {}

  task<dns::result> resolve(const char* host, std::uint16_t type, io::cancel_token stop) {
    if (type == dns::type_a)
      asked.emplace_back(host);
    dns::result found;
    found.type = type;
    found.code = dns::status::no_such_name;
    bool hangs = false;
    for (const entry& each : known_) {
      if (each.name != host)
        continue;
      fill(found, each);
      hangs = each.hangs;
    }
    if (hangs)
      (void)co_await loop_->sleep_for(time::seconds(3600), stop);
    if (stop.requested())
      found.code = dns::status::canceled;
    co_return found;
  }

  std::vector<std::string> asked; // each lookup's name, in order

private:
  static void fill(dns::result& found, const entry& known) {
    const bool four = known.address.is_v4_mapped();
    found.code = known.ends_as;
    if (found.code != dns::status::ok)
      return;
    if (four != (found.type == dns::type_a)) {
      found.code = dns::status::no_data;
      return;
    }
    const std::size_t skip = four ? 12 : 0; // the mapped form's first bytes
    std::memcpy(found.addresses[0].data(), known.address.bytes.data() + skip, 16 - skip);
    found.count = 1;
  }

  exec::executor* loop_;
  std::vector<entry> known_;
};

} // namespace vtr::net::testing
