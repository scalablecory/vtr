// Does a name server know all our machines? Asks for many names over one secure connection, all at
// once, with dns::question_stream and a stream of the program's own. The server and the machines
// are made up here.
#include <cstddef>
#include <list>
#include <print>
#include <span>
#include <string_view>
#include <vtr/dns/question_stream.hpp>
#include <vtr/dns/testing/private_server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/tls/connect.hpp>

using namespace vtr;

// guide: program
task<void> check_names(auto& net, std::span<const std::string_view> names) {
  auto resolver = net.resolver(); // has nothing to look up: the server is an address
  auto below = co_await net::connect(net, resolver, "192.0.2.53", 853);
  auto stream = co_await tls::over(net, std::move(below), "dns.example");

  std::byte incoming[2048], outgoing[1024];
  auto chance = random::generator::from(net.entropy());
  dns::question_stream line(incoming, dns::carrier::encrypted, chance);
  std::list<dns::stream_question> questions; // each stays where it is
  for (const auto name : names)
    line.ask(questions.emplace_back(name, dns::type_a));

  while (const std::size_t size = line.to_send(outgoing).size()) {
    auto out = lease::borrow(outgoing);
    out.commit(static_cast<std::uint32_t>(size));
    co_await io::write_all(stream, std::move(out));
  }
  while (line.has_open()) {
    const auto got = co_await stream.read(lease::borrow(line.space()));
    if (*got.status == 0) {
      std::println("the server hung up");
      break;
    }
    if (!line.received(*got.status)) {
      std::println("that is no name server");
      break;
    }
  }

  auto name = names.begin();
  for (const auto& question : questions) {
    const auto& said = question.answer();
    std::println("{:<18}{}", *name++,
                 !said ? "no answer"
                 : said->count == 0
                     ? "is missing"
                     : io::text(io::ipv4_address{load_be32(&said->addresses[0][0])}).c_str());
  }
}
// guide: end

int main() {
  net::testing::made_up_network net;
  net.add_host("printer.example");
  net.add_host("scanner.example");
  dns::testing::private_server names(net, "192.0.2.53", "dns.example");
  const std::string_view ours[] = {"printer.example", "scanner.example", "coffee.example"};
  net::run(net, [&](auto& on) { return check_names(on, ours); });
  std::println("{} connection, {} questions", names.connections(), names.asked().size());
}
