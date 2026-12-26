// A web server on a made_up_network, for the test of a program that uses web::client:
//
//   net::testing::made_up_network net;
//   web::testing::server trains(net, "https://trains.example");
//   trains.answer("/next?from=Utrecht", R"([{"to": "Leiden", "minutes": 4}])");
//   net::run(net, ask);
//   trains.certificate_expired();
//   net::testing::expect_failure(net, ask, web::error::certificate_expired);
//
// It speaks HTTP/1.1, and TLS 1.3 for https, with a certificate for its host that the network's
// own authority signed. The program checks it as everywhere. What is said of the server counts
// from the next connection or request on; how it fails stays until works_again().
#pragma once

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/net/testing/server.hpp>
#include <vtr/time/time.hpp>

namespace vtr::web::testing {

// An answer that needs more than a body. A Content-Length is added.
struct reply {
  int status = 200;
  std::vector<std::string> fields; // "Content-Type: text/plain"
  std::string body;
};

// What came to the server.
struct request {
  std::string method; // "GET"
  std::string target; // "/next?from=Utrecht"
  std::string head;   // all of it: the first line and the fields, with their line ends
  std::string body;
};

// The server. It ends before its network, and is made and ended while no program runs on that.
class server {
public:
  // `origin` is a scheme and a host, a name or an address, and a port if it is not the scheme's.
  // The machine is made if there is none. Throws: invalid_argument for what is no origin;
  // state_conflict (address_in_use) when a server has that port.
  server(net::testing::made_up_network& net, std::string_view origin);
  ~server();
  server(const server&) = delete;
  server& operator=(const server&) = delete;

  // What it answers to every request for `path`, whatever the method. A path without a query
  // stands for those with one that have no answer of their own. For others it is 404.
  void answer(std::string_view path, std::string_view body, int status = 200);
  void answer(std::string_view path, reply with);
  // In place of an answer, once the request has come: these steps, whose bytes are the whole
  // answer, head included.
  void plays(std::string_view path, std::initializer_list<net::testing::step> steps);

  // The requests so far, and how many were for this path (as answer takes it).
  [[nodiscard]] std::vector<request> requests();
  [[nodiscard]] std::size_t requests(std::string_view path);

  // --- how it fails ---------------------------------------------------------------------------

  // The certificate's last day was yesterday; it is for another host; or an authority signed it
  // that this network does not know. For https.
  void certificate_expired();
  void certificate_of(std::string_view other_host);
  void certificate_not_trusted();
  // Nobody listens.
  void refuse_connections();
  // Each answer stops after that many bytes, its head counted: the server says nothing more, or
  // closes the connection.
  void hang_after(std::size_t bytes);
  void hang_up_after(std::size_t bytes);
  // Each answer comes a byte at a time.
  void drip(time::duration after_each = time::seconds(1));
  // Ends all of these. The answers stay.
  void works_again();

private:
  struct state;
  state* state_; // its own
};

} // namespace vtr::web::testing
