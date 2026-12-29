// The program behind an address of this computer, and the time that it computes.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

namespace load {

// All processes that listen at the address: a server may have several, one for each processor.
class server_process {
public:
  // The error is a line for the person who runs the tool: nobody here listens there, or it is a
  // program of somebody else, into which this one cannot look.
  [[nodiscard]] static std::expected<server_process, std::string>
  behind(const vtr::io::ipv6_endpoint& at);

  // "hello_web (process 4711)", or "nginx (5 processes)".
  [[nodiscard]] const std::string& name() const noexcept { return name_; }

  struct times {
    vtr::time::duration computed{}; // since it began: its own work and the system's for it
    // What its threads of now have stood in line for a processor that another thread had.
    vtr::time::duration waited{};
  };
  // Nothing when one of its processes has ended.
  [[nodiscard]] std::optional<times> until_now() const;

  // How many processors it can keep busy now: as many as it has threads, and no more than those
  // on which they may run. 0 when it has ended.
  [[nodiscard]] std::size_t processors() const;

private:
  std::vector<int> processes_;
  std::string name_;
};

// The sockets that listen at `at`, by their numbers in the kernel's lists /proc/net/tcp and
// tcp6: those bound to that very address, or if there are none those bound to all.
[[nodiscard]] std::vector<std::uint64_t> listening_at(const vtr::io::ipv6_endpoint& at,
                                                      std::string_view tcp, std::string_view tcp6);

} // namespace load
