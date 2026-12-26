# x509-windows: the authorities that this Windows trusts

A browser believes a server because some authority has signed for it, and Windows has a
list of those authorities. This small library reads that list for
[`x509`](../../../libraries/security/x509/USAGE.md).

**With Windows' own TLS you need nothing of this:** WinHTTP and Schannel check a server
themselves, and fetch an authority that is still missing, which this library does not. To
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
- **Call it once, when the program starts.** It reads the store anew each time. A program
  that runs for months calls it again now and then.
- **No list is an exception,** and not an empty list.
- **Only authorities for servers are in it.** One that Windows trusts for signed programs
  or e-mail alone is left out, and so is what stands under "Untrusted Certificates".
- **Microsoft's own list of distrusted certificates is not read.** Windows keeps it
  elsewhere, and a program with Windows' own TLS has its protection.
- **`left_out()` is how many the library could not read.**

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
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/x509/system_anchors.hpp>

namespace x509 = vtr::x509;

int main(int argc, char** argv) try {
  const x509::certificate_list trusted = x509::system_anchors();
  std::printf("%zu authorities are trusted here for servers\n", trusted.certificates().size());
  if (argc < 2)
    return 0;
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
  const bool there = std::ranges::any_of(trusted.encoded(), [&](x509::bytes known) {
    return std::ranges::equal(known, ours->encoded()[0]);
  });
  std::puts(there ? "ours is one of them" : "ours is NOT among them: bring it along");
  return there ? 0 : 1;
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
  everywhere else. Wanted: that Windows is asked for the one that is missing.
- "Microsoft's own list of distrusted certificates is not read" breaks 4: a certificate
  that Windows warns of is believed here. Wanted: each one of a chain is looked up in it.
