# x509-windows: the certificate authorities that this Windows trusts

A browser believes a server because some authority has signed for it, and Windows has a
list of those authorities. This small library reads that list for
[`x509`](../../../libraries/security/x509/USAGE.md).

**With Windows' own TLS you need nothing of this:** WinHTTP and Schannel check a server
themselves, and fetch from Microsoft an authority that this computer does not have. To
look at the list, start `certmgr.msc`. For anything that matters, take Windows' own today:
[nobody outside has examined these
libraries](../../../libraries/security/x509/USAGE.md).

## What you get

Link `vtr::x509-windows`. It has one function, `x509::system_anchors()`, whose list goes
to `verify_chain_for`, and [`x509-crypto`'s
guide](../../../libraries/security/x509-crypto/USAGE.md) asks with it whether to believe a
server. **A program for Linux too** links `vtr::x509-system`, and includes the same
header.

- **Bring your authority along** when the servers are your own. Trust that one, from a
  file that you ship. Then none of the others can speak for your server, and the next
  point does not concern you.
- **A good server can be unknown here.** Windows brings only some authorities, and loads
  another when its own check first needs it. A server that is `unknown_issuer` here and
  fine in a browser is most often this.
  [`tls::connect`](../../../libraries/security/tls-connect/USAGE.md#on-windows) asks
  Windows for the missing one, and Windows then adds it to its list.
- **Give the list whole,** and not a span of its certificates, to `verify_chain_for` or
  `tls::connect`. It also knows whom Windows distrusts, by Microsoft's list and by what
  stands under "Untrusted Certificates": a server's own certificate or one above it. And
  some authorities count only for certificates from before a date: `certificates()` leaves
  those out, so a good server can be unknown to whoever takes that span.
- **Call it once, when the program starts.** It reads the store anew each time. A program
  that runs for months calls it again now and then.
- **No list is an exception,** and not an empty list. So is a list of distrusted ones
  that cannot be understood.
- **Only authorities for servers are in it.** So `certmgr.msc` shows more: also those for
  signed programs or e-mail alone, and those that Windows no longer trusts.
- **`left_out()` is how many the library could not read.** It does not count those that
  Windows does not trust for servers.

Which certificates were withdrawn it does not know. [The rest that it leaves
out](README.md#not-supported).

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

Is our authority on the customer's PC?

<!-- example: examples/x509_windows_first.cpp -->
```cpp
// Before an update service goes to a customer's PC: whom does this Windows trust for servers,
// and is the authority that signed our update server among them?
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/x509/system_anchors.hpp>

namespace x509 = vtr::x509;

int main(int argc, char** argv) try {
  const x509::certificate_list trusted = x509::system_anchors();
  std::printf("%zu authorities are trusted here for servers\n", trusted.size());
  if (argc < 2)
    return vtr::end_of_output(0, 2); // 2 when it cannot be written
  std::ifstream file(argv[1], std::ios::binary);
  if (!file) {
    std::fprintf(stderr, "cannot read %s\n", argv[1]);
    return 2;
  }
  const auto ours = x509::read_pem(std::string(std::istreambuf_iterator<char>(file), {}));
  if (!ours) {
    std::fprintf(stderr, "%s: %s\n", argv[1], x509::describe(ours.error()).data());
    return 2;
  }
  const auto is_ours = [&](const x509::certificate& known) {
    return std::ranges::equal(known.der, ours->encoded()[0]);
  };
  const x509::trusted_view all = trusted.trusted();
  if (std::ranges::any_of(all.certificates(), is_ours)) {
    std::puts("ours is one of them");
    return vtr::end_of_output(0, 2);
  }
  // Windows trusts some only for certificates from before a date.
  if (const auto at = std::ranges::find_if(all.dated(), is_ours); at != all.dated().end()) {
    using namespace std::chrono;
    const sys_seconds until{
        seconds(all.dates()[static_cast<std::size_t>(at - all.dated().begin())])};
    const year_month_day day(floor<days>(until));
    std::printf("ours is one of them, for certificates issued until %d-%02u-%02u\n",
                static_cast<int>(day.year()), static_cast<unsigned>(day.month()),
                static_cast<unsigned>(day.day()));
    return vtr::end_of_output(0, 2);
  }
  std::puts("ours is NOT among them: bring it along");
  return vtr::end_of_output(1, 2);
} catch (const vtr::failure& e) { // no list: every server would look like a false one
  std::fprintf(stderr, "%s\n", e.what());
  return 2;
}
```

The number, `...` here, is your system's. Give the program your authority's certificate,
as PEM, and it says whether that is among them:

<!-- output: examples/x509_windows_first.out -->
```text
... authorities are trusted here for servers
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

One call does its task, as far as Windows' store goes.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not reviewed for production use" breaks 4: whom a program believes matters. Wanted: a
  review by people who do this for a living.
- "A good server can be unknown here" breaks 4: a user meets it with a server that works
  everywhere else. `tls::connect` has Windows look on this computer. Wanted: also what
  only Microsoft's servers have.
