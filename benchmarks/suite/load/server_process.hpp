// The program behind an address of this computer, and the time that it computes.
#pragma once

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/io/address.hpp>
#include <vtr/json/members.hpp>
#include <vtr/time/time.hpp>

namespace load {
namespace windows {
class wsl_script;
}

// What a machine without an operating system says that it did, as ../servers/vtr/models.hpp has it
// (mirrored there: change both). Each number is since its start, but for the connections of TCP
// that a core has at that moment.
struct core_work {
  std::uint64_t connections = 0, passes = 0, sleeps = 0, interrupts = 0;
  std::uint64_t frames_received = 0, frames_sent = 0;
  static constexpr auto json = vtr::json::members();
};
struct machine_work {
  std::uint64_t frames_between_cores = 0;
  std::vector<core_work> cores; // core 0 first
  static constexpr auto json = vtr::json::members();
};

// What a server had computed at a moment: its processes and their children.
struct server_times {
  struct process {
    vtr::time::duration computed{}; // since it began: its own work and the system's for it
    vtr::time::duration children{}; // of those that have ended, their whole lives
  };
  struct thread {
    vtr::time::duration computed{};
    vtr::time::duration waited{}; // stood in line for a processor that another thread had
  };
  std::int64_t at_ns = 0; // on the steady clock
  std::map<int, process> processes;
  std::map<int, thread> threads;
  std::optional<machine_work> machine = {}; // of a machine that tells it
};

// What it used between two moments, as parts of the time between them.
struct server_work {
  double processors = 0; // that were busy with it: 1.5 is one and a half
  double busiest = 0;    // of its threads, how much of one processor: 1 is a full one
  int busiest_one = 0;   // that thread's number; of a machine, its core
  // The same of each thread that is still there, by their numbers: of a machine, core 0 first.
  std::vector<double> threads = {};
  double in_line = 0; // of the time in which its threads wanted a processor
  vtr::time::duration computed{};
  double seconds = 0; // from one moment to the other
  // Of a machine that tells it: what it did in them, and its connections at the second moment.
  std::optional<machine_work> machine = {};
};
// Whether this system tells how long a thread stood in line for a processor. Where it does not, as
// on Windows, each `waited` and `in_line` is 0 and says nothing.
[[nodiscard]] bool lines_are_told() noexcept;
// Children that began and ended in between are in it once their parent has taken note.
[[nodiscard]] server_work work_between(const server_times& before, const server_times& after);

// What a server's processes hold at a moment.
struct holding {
  // Bytes that are its own, in memory or swapped out: not the pages of its program's file, which
  // the system can throw away. What its processes share counts once, as the largest share of one.
  // What the system keeps for it, as the buffers of its sockets, is not in it. On Windows it is
  // what the system has promised them, also where nothing was written yet.
  std::uint64_t memory = 0;
  std::uint64_t files = 0; // that are open, sockets among them; on Windows all handles
};

// The processors on which a thread may run, by their numbers.
using processor_set = std::bitset<1024>;
// On how many processors a server may run, as far as its threads show it. A library can set those
// of its own threads whatever the server was given, as MsQuic does.
struct allowance {
  std::size_t given = 0;     // by the first threads of its processes; 0: it has ended
  std::size_t all = 0;       // of all threads together
  bool threads_agree = true; // else nobody can say which of the two the server was given
};
// The threads agree when the first ones have all processors of the others; and also when each has
// processors of its own or the same as another, as in a server that binds a thread to each.
[[nodiscard]] allowance allowance_of(std::span<const processor_set> first,
                                     std::span<const processor_set> others);

// What ../looks.py says of programs in WSL to one on Windows, up to its "end".
struct look_from_wsl {
  server_times times;
  holding holds;
  std::vector<processor_set> first;  // the first threads of the processes
  std::vector<processor_set> others; // the other threads
};
// Nothing when a line has another form than that script gives it.
[[nodiscard]] std::optional<look_from_wsl> read_look(std::string_view text);

// "0-3,8": the processors of a set by their numbers.
[[nodiscard]] std::string numbers_text(const processor_set& which);

// A program's arguments as a result may keep them. A password can be in any of them, in any form,
// so nothing is guessed: the program itself is kept, with "~" for `home`, the names of its
// options, and of the options that the suite's servers have the numbers and the addresses on this
// computer. For all else stands "(not kept)".
[[nodiscard]] std::vector<std::string> arguments_to_keep(std::span<const std::string> arguments,
                                                         std::string_view home);

// What a file of the system's says; empty when it cannot be read, which a process of anybody's
// brings about that ends after its file was opened.
[[nodiscard]] std::string text_of(const std::string& path);

// Which of the two ports of one number: that of QUIC is UDP's.
enum class port_kind : std::uint8_t { tcp, udp };

// All processes that listen at the address (a server may have several, one for each processor),
// or those that the user names. Their children belong to them: a server can listen in one process
// and work in others.
class server_process {
public:
  // The error is a line for the person who runs the tool: nobody here listens there, or it is a
  // program of somebody else, into which this one cannot look.
  [[nodiscard]] static std::expected<server_process, std::string>
  behind(const vtr::io::ipv6_endpoint& at, port_kind kind = port_kind::tcp);
  // The programs that listen at these ports of 127.0.0.1, as one. Nothing when one of them is not
  // seen. On Windows they are looked for in WSL, by a script that stays there as long as this
  // object, and what is told of such a one is until_now(), holds(), processors() and given().
  [[nodiscard]] static std::optional<server_process> at_all(std::span<const std::uint16_t> ports);
  // The error: which of the numbers is no process.
  [[nodiscard]] static std::expected<server_process, std::string> named(std::vector<int> numbers);
  // This program.
  [[nodiscard]] static server_process this_one();

  // "hello_web (process 4711)", or "nginx (5 processes)".
  [[nodiscard]] const std::string& name() const noexcept { return name_; }
  // How many sockets that listen there belong to processes of other users, whose work is missing.
  [[nodiscard]] std::size_t hidden() const noexcept { return hidden_; }

  // Finds the children of its processes. On Windows that is a list of all that runs there, which
  // takes a processor for some 10 ms and may stop a thread that makes a load: so it is asked for
  // before a run and after it, and what is asked of this object meanwhile is of those that were
  // found. Linux finds them each time. Whether one began or ended since the last time.
  bool look_up() const; // NOLINT(modernize-use-nodiscard): before a run nobody asks

  // Nothing when one of its processes has ended, or on Windows when it is not told of all of them.
  // All threads of now are in it, and their work.
  [[nodiscard]] std::optional<server_times> until_now() const;

  // What they hold now, as until_now().
  [[nodiscard]] std::optional<holding> holds() const;

  // Takes the processes of the other one in, for what is asked of both together.
  void join(const server_process& other);

  // The numbers of its processes and of their children, as look_up() finds them.
  [[nodiscard]] std::vector<int> numbers() const;

  // On how many processors it may run, by its threads of now.
  [[nodiscard]] allowance processors() const;
  // Those on which the first threads of its processes may run.
  [[nodiscard]] processor_set given() const;

  // Of its first process: its arguments_to_keep(), with the program itself, and which
  // start of a program that was, "4711, 158230.12 s after the computer's", or on Windows
  // "4711, 2030-01-31T12:00:00.123Z". Empty when it has ended.
  [[nodiscard]] std::vector<std::string> arguments() const;
  [[nodiscard]] std::string start() const;

private:
  void call_it_by_its_processes();

  std::vector<int> processes_; // without their children
  // On Windows alone: with them, as look_up() found them, and when each began (a number is given
  // again).
  mutable std::map<int, std::uint64_t> family_;
  std::string name_;
  std::size_t hidden_ = 0;
  std::shared_ptr<windows::wsl_script> in_wsl_; // who looks at them there; on Windows alone
};

// The sockets that listen at `at`, by their numbers in the kernel's lists /proc/net/tcp and tcp6,
// or udp and udp6: those bound to that very address, or if there are none those bound to all.
// On Linux only.
[[nodiscard]] std::vector<std::uint64_t> listening_at(const vtr::io::ipv6_endpoint& at,
                                                      std::string_view list, std::string_view list6,
                                                      port_kind kind = port_kind::tcp);

// The datagrams that the system threw away since a socket began, as the socket had no room for
// them, by the socket's number: of all on this port of UDP, whatever address each is bound to.
using datagram_losses = std::map<std::uint64_t, std::uint64_t>;
// By the kernel's lists /proc/net/udp and udp6. On Linux only.
[[nodiscard]] datagram_losses losses_in(std::uint16_t port, std::string_view list,
                                        std::string_view list6);
// Those of now. Empty where this system has no such socket, or tells nobody.
[[nodiscard]] datagram_losses losses_until_now(std::uint16_t port);
// Those between two moments; nothing when there was no such socket at one of them.
[[nodiscard]] std::optional<std::uint64_t> lost_between(const datagram_losses& before,
                                                        const datagram_losses& after);

} // namespace load
