# dns-over-tls: names looked up without anybody on the way reading them

A page may come over `https`, but the question where its server is goes out first, in
plain text: whoever runs the café's Wi-Fi reads `clinic.example`, and can answer it with
an address of their own. DNS over TLS puts the question into a secure connection to a name
server that proves who it is. Many systems can do that for all programs at once
(systemd-resolved's `DNSOverTLS=yes`, Android's "Private DNS"), and where yours does, you
need nothing here. This library is for the program that must not depend on it, and for the
device that has no such system.

## A first program

It shows when a clinic is open, from its web page. The caller says who the name server is:

<!-- example: examples/clinic.cpp -->
```cpp
// Shows when the clinic is open. The name server that is asked is on the command line: its
// address, and the name that its certificate has to have.
#include "clinic.hpp"

#include <cstdio>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>

int main(int argc, char** argv) try {
  if (argc != 3)
    return std::puts("usage: clinic ADDRESS NAME"), 1;
  net::run([&](auto& plain) {
    return show_hours_in_private(plain, {.address = argv[1], .name = argv[2]});
  });
  return end_of_output(); // 1 when a full disk did not take all of it
} catch (const failure& e) {
  std::println("clinic.example: {}", e.what());
  return 1;
}
```

The rest is in a header, so that a test can have it too:

<!-- example: examples/clinic.hpp -->
```cpp
// When a clinic is open, as its web page says, without telling the network that somebody asked for
// the clinic's name: the program that clinic.cpp runs on this system's network, and
// clinic_test.cpp on one that it makes up.
#pragma once

#include <print>
#include <vtr/dns/over_tls.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;

task<void> show_hours(auto& net) {
  web::client web(net);
  auto page = co_await web.get("https://clinic.example/hours");
  if (page.ok())
    std::print("{}", co_await page.text());
  else
    std::println("{}", page.reason()); // 404 Not Found
}

task<void> show_hours_in_private(auto& plain, dns::tls_server server) {
  dns::over_tls net(plain, {server});
  co_await show_hours(net);
}
```

One line is about names, `dns::over_tls net(plain, {server});`. It is a network made of
the one that the program has, and `web::client`, `tls::connect`, `net::connect` and
`ntp::ask` take it like any other.

<!-- output: examples/clinic.out -->
```text
$ clinic 192.0.2.53 dns.example
Monday to Friday, 8:00 to 17:00
(asked in private on 1 connection: [AAAA] clinic.example, [A] clinic.example; in the clear: 0)
$ clinic 192.0.2.53 dns.other.example
clinic.example: names could not be looked up in private: the name server's certificate is for another name
$ clinic 127.0.0.2 dns.example
clinic.example: names could not be looked up in private: the name server cannot be reached, or does not answer
(now the clinic is in this computer's hosts file)
$ clinic 127.0.0.2 dns.example
Monday to Friday, 8:00 to 17:00
(in the clear: 0)
```

The lines in parentheses are the test's, which has OpenSSL and dnsmasq as the name server,
and counts what is asked beside it in the clear.

The name server's operator publishes both its address and its name. The name is not looked
up: it is what the server's certificate has to say. A server with a certificate of its own
making is given with that one's fingerprint, `{.address = "10.0.0.7", .exactly =
"AB:CD:..."}`.

There is no server by default, since every one sees all the names that it is asked for:
let the user choose whom to trust with that. Up to three can be named, and the next is
asked when one does not answer. The connection stays open while names are asked for and
takes about 70 KiB; 10 s after the last answer it is closed. Link `vtr::dns-over-tls`.

What stays in sight is the address that the program then connects to, and most often the
name in the first message of the page's own TLS connection. Private names keep the café
from reading and changing the answers; they don't hide where you go from somebody who
looks up who has that address.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Use it on a device without a clock

A certificate has a first and a last day, so somebody has to say what day it is. This pill
box asks a time server by its address first, and carries the clinic's authorities in its
own image:

<!-- example: examples/pill_box.cpp#program -->
```cpp
task<void> fill(auto& plain, std::span<const x509::certificate> roots) {
  std::optional<ntp::answer> told;
  while (!told) {
    try {
      told = co_await ntp::ask(plain, "10.0.0.20"); // an address, so no name is looked up
    } catch (const failure& e) {
      std::println("no time yet: {}", e.what());
    }
    if (!told)
      (void)co_await plain.loop().sleep_for(1_min);
  }
  net::told_time clock(*told, plain.loop());

  dns::over_tls net(plain, {{.address = "10.0.0.20", .name = "dns.example"}},
                    {.authorities = roots, .clock = clock});
  web::client web(net, {.authorities = roots, .clock = clock});
  auto page = co_await web.get("https://clinic.example/today");
  std::println("{}", co_await page.text());
}
```

<!-- output: examples/pill_box.out -->
```text
2 white, 1 blue
(the home's name server was asked 0 times)
```

The first lookup waits until the machine has its own address, as a connect does. The time
server's answer has no signature: who can forge it can bring back an expired certificate,
but cannot make one.

## Ask for many names at once

All lookups on one `over_tls` share a connection, so a loop over a hundred names has one
handshake. Below that is the protocol alone, `dns::question_stream`, for who has a stream
already and wants to see each answer. It does no I/O and takes no memory:

<!-- example: examples/check_names.cpp#program -->
```cpp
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
```

<!-- output: examples/check_names.out -->
```text
printer.example   198.18.0.1
scanner.example   198.18.0.2
coffee.example    is missing
1 connection, 3 questions
```

Answers come in the server's order, and each finds its question. A question that has none
when the stream ends can be asked again on the next stream. `check_names` waits as long as
the server likes; `over_tls` ends such a connection after 10 s.

## When it goes wrong

A name that does not exist is what it always was, `there is no such name`. When no name
server can be asked, nothing is asked in the clear instead. The call throws, and `what()`
says why: `names could not be looked up in private:` and then

| The rest | What to do |
|---|---|
| `the name server cannot be reached, or does not answer` | Some networks close port 853. Try another network, or another server. |
| `the name server's certificate is for another name` | Compare the name with what the operator publishes. If it is right, somebody else answers there. |
| `the name server's certificate has expired`, or a clock that is not set | Look at the machine's own clock first. |

`dns::no_private_names(e)` is true for these failures and for no other, so a program can
offer the user a choice. It should be the user's: a program that falls back by itself is
one that anybody on the way can make fall back.

A wrong list of servers (an address that is none, port 53, the same one twice) is an
`invalid_argument` from the constructor, before anything is sent.

## Testing your program

`clinic.hpp` runs as it is on a network that the test makes up, against a name server that
the test tells what to do:

<!-- example: examples/clinic_test.cpp#test -->
```cpp
net::testing::made_up_network net;
web::testing::server clinic(net, "https://clinic.example");
clinic.answer("/hours", "Monday to Friday, 8:00 to 17:00\n");
dns::testing::private_server names(net, "192.0.2.53", "dns.example");
net.names_silent(); // whatever is asked in the clear is not answered
net::run(net, ask);

names.certificate_until(-1); // its last day was yesterday
net::testing::expect_failure(net, ask, dns::privacy_error::expired);
```

<!-- output: examples/clinic_test.out -->
```text
Monday to Friday, 8:00 to 17:00
```

`private_server` can also be silent, slow, talk nonsense, or have made its certificate
itself, and `asked()` has the names that it was asked for.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

It works against OpenSSL in front of dnsmasq, and on the native stack over a cable that
loses frames. No public name server has been asked yet.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Session resumption: each connection has a whole handshake" breaks 4: a program that
  asks once a minute pays for a handshake each time. Wanted: the ticket of the last
  connection, kept by `over_tls`.
