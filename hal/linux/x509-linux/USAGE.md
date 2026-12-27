# x509-linux: the certificate authorities that this Linux trusts

A browser believes a server because some authority has signed for it, and the system has a
list of those authorities. This small library reads that list for
[`x509`](../../../libraries/security/x509/USAGE.md).

**With OpenSSL you need nothing of this:** `SSL_CTX_set_default_verify_paths` is one call,
and `openssl x509 -in site.pem -noout -issuer` says who signed a certificate. OpenSSL is
also what to take today for anything that matters: [nobody outside has examined these
libraries](../../../libraries/security/x509/USAGE.md). Read on if your program has no
OpenSSL below it.

## What you get

Link `vtr::x509-linux`. It has one function, `x509::system_anchors()`, whose list goes to
`verify_chain_for`, and [`x509-crypto`'s
guide](../../../libraries/security/x509-crypto/USAGE.md) asks with it whether to believe a
server. **A program for Windows too** links `vtr::x509-system`, and includes the same
header.

- **Call it once, when the program starts.** It reads the file anew each time. A program
  that runs for months calls it again now and then: authorities come and go with the
  system's updates.
- **No list is an exception,** and not an empty list. A small container often has none:
  `apt install ca-certificates` or `apk add ca-certificates` brings one. Do not go on
  without: a program that then believes everybody is worse than one that stops.
- **No variable changes the list.** `SSL_CERT_FILE` is not looked at, because whoever sets
  it would choose whom your program trusts. For a file of your own, pass its path:
  `const char* mine[] = {"/etc/heating/ca.pem"};` and `system_anchors(mine)`.
- **Your own servers need only your own authority.** Trust that one, from a file that you
  ship. Then none of the others can speak for your server.
- **`left_out()` is how many the library could not read.** A few are normal. If a server
  is `unknown_issuer` here and fine in a browser, look at this number.

Which servers a company's own proxy may speak for, or which certificates were withdrawn,
the file does not say. [The rest that it leaves out](README.md#known-hazards).

[In your own program](../../../libraries/USAGE.md#in-your-own-program): how CMake gets
this library.

## What then works

How many of the authorities will still be good on a box that nobody updates?

<!-- example: examples/x509_linux_first.cpp -->
```cpp
// A box goes into a cellar for ten years. How many of the authorities that it trusts today
// are still good on its last day, if nobody ever updates it?
#include <chrono>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/x509/system_anchors.hpp>

using namespace std::chrono;

int main() try {
  const vtr::x509::certificate_list trusted = vtr::x509::system_anchors();
  const sys_seconds last_day = floor<seconds>(system_clock::now()) + years(10);
  int still_good = 0;
  for (const auto& authority : trusted.certificates())
    still_good += sys_seconds(seconds(authority.not_after)) >= last_day ? 1 : 0;
  std::printf("%zu authorities are trusted here today\n", trusted.certificates().size());
  std::printf("%d of them in ten years\n", still_good);
} catch (const vtr::failure& e) { // no list: every server would look like a false one
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}
```

The numbers, `...` here, are your system's:

<!-- output: examples/x509_linux_first.out -->
```text
... authorities are trusted here today
... of them in ten years
```

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

One call does its task. How far you can trust what it stands on is the open question.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not reviewed for production use" breaks 4: whom a program believes matters. Wanted: a
  review by people who do this for a living.
- "An authority that is only partly trusted counts in full" breaks 4: a certificate that a
  browser refuses is taken. Wanted: Mozilla's dates, from a file that has them.
