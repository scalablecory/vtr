# x509-crypto: tell who signed a certificate, or a bill

A certificate says "I am www.example.com". A signature under it says who believes that.
[`x509`](../x509/USAGE.md) reads certificates and finds the way from a server to somebody
you trust, but it can do no arithmetic. This small library does it, with
[`crypto`](../crypto/USAGE.md), and asks the whole question in one call.

**To protect something that matters, take [OpenSSL](https://docs.openssl.org/) today.** It
does this and `x509`'s part together, and many people have examined it for many years.

**No outsider has examined this library, nor the two under it.** It is four short files,
written by Claude, an AI model. The first closed a gap that the [review of
2026-12-11](../../../plan/reviews/2026-12-11-p10-crypto-x509.md) had found; the review has
seen none of the four, nor much of what the other two libraries are today. Where OpenSSL
is installed, the tests ask it about the same signatures, and it agrees. They do not ask
it about broken keys. [What `crypto` promises, and what it does
not](../crypto/USAGE.md), decides what this is worth.

What it is for: programs with no OpenSSL below them that check a chain or a signature
without TLS. This repository's TLS has code of its own for it, so only tests and examples
have used this library so far.

It also makes the certificate of a device that no authority signs for, such as
`heating.local`: [`x509`'s
guide](../x509/USAGE.md#a-certificate-of-its-own-for-a-device) shows one that keeps it
over a restart. And it reads the two files that an authority gives a server, and says when
they do not belong together (`server_credentials`): a web server has that as
[`web::from_files`](../../net/web-server/USAGE.md#serve-strangers-with-a-certificate-that-they-believe).

## A first program

A server's certificates are in a file. Would this machine believe them, for this name, now?

<!-- example: examples/x509_crypto_server.cpp -->
```cpp
// A server's certificates, saved to a file: would this machine believe them, for this name,
// now?
#include <chrono>
#include <fstream>
#include <iterator>
#include <print>
#include <string>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/x509-crypto/chain.hpp>
#include <vtr/x509/pem.hpp>
#include <vtr/x509/system_anchors.hpp> // vtr::x509-system: Linux or Windows

namespace x509 = vtr::x509;
using namespace std::chrono;

int main(int argc, char** argv) try {
  if (argc != 3) {
    std::println(stderr, "usage: {} HOST CHAIN.pem", argv[0]);
    return 2;
  }
  std::ifstream file(argv[2], std::ios::binary);
  if (!file) {
    std::println(stderr, "cannot read {}", argv[2]);
    return 2;
  }
  const auto sent = x509::read_pem(std::string(std::istreambuf_iterator<char>(file), {}));
  if (!sent) {
    std::println(stderr, "{}:{}: {}", argv[2], sent.error().line, x509::describe(sent.error()));
    return 2;
  }

  // Not asked: whether whoever shows this chain holds its key (TLS checks that), and whether
  // a certificate was withdrawn.
  const x509::certificate_list trusted = x509::system_anchors(); // read once, at the start
  const auto now = floor<seconds>(system_clock::now());
  const auto answer = vtr::x509_crypto::verify_chain_for(argv[1], sent->encoded(), trusted, now);
  if (!answer) { // which one, counted as the server sent them, and why
    std::println("{}: certificate {}: {}", argv[1], answer.error().at + 1,
                 x509::to_string(answer.error().why));
    return vtr::end_of_output(1, 2);
  }
  std::println("{}: believed", argv[1]);
  return vtr::end_of_output(0, 2); // 2 when the answer cannot be written
} catch (const vtr::failure& e) {  // this machine has no list of whom it trusts
  std::println(stderr, "{}", e.what());
  return 2;
}
```

Here it gets a certificate that was made for a test, so nobody trusts it:

<!-- output: examples/x509_crypto_server.out -->
```text
$ x509_crypto_server www.example.com chain.pem
www.example.com: certificate 1: unknown_issuer
$ x509_crypto_server www.example.org chain.pem
www.example.org: certificate 1: host_mismatch
```

For a real server, `openssl s_client -connect www.example.com:443 -showcerts </dev/null >
chain.pem` saves what it sends, and the program takes that file as it is. "Certificate 1"
is the first one that the server sent, its own, and `unknown_issuer` says that no
authority on this machine has signed it: often the server forgot to send the one between.
A number that is one higher than the server sent means your own trusted one.

Link `vtr::x509-crypto` and `vtr::x509-system`, which is the list of
[Linux](../../../hal/linux/x509-linux/USAGE.md) or of
[Windows](../../../hal/windows/x509-windows/USAGE.md), each with things that it does not
know. For your own servers trust your own authority instead: `x509::read_pem` on its file
gives the same kind of list.

**What `verify_chain_for` does not do:**

- **It does not know who sent the chain.** Anybody can copy a server's certificates.
  Whoever shows them must also sign something new with the key. TLS asks for that; without
  TLS it is your task.
- **It does not ask whether a certificate was withdrawn.** One whose key was stolen
  yesterday is good here until it expires.
- **It asks nobody for an authority.** It reads what you give it and nothing else. On
  Windows a list can lack one that Windows would find:
  [`tls::connect`](../tls-connect/USAGE.md#on-windows) asks for that.

Give it the list whole, as here, and it also refuses, as `distrusted`, what your system
distrusts: on Windows that is Microsoft's list. Windows also trusts some authorities only
for certificates from before a date, and the list knows which. A span of the list's
certificates has lost the one, and lacks those authorities.

The name has to be the one that you asked for, never one that the server sent. The time is
yours, in whole seconds: [what it is worth](../x509/USAGE.md#is-this-the-server-i-asked-for)
if the clock is wrong. Without an operating system there is no `system_clock`: write
`x509_crypto::judged_at::seconds_since_1970(count)`.

### Only the algorithms that you need

`verify_chain_for` knows the five that `x509` knows: ECDSA with the curves P-256 and
P-384, Ed25519, and RSA in its two forms, PKCS#1 v1.5 and PSS. The servers of the world
need them all. If all certificates are your own, name what they use, and the program links
nothing else:

<!-- example: examples/x509_crypto_first.cpp -->
```cpp
// Is this certificate really signed by somebody I trust? One bit of it is changed to see.
#include "chain.hpp" // certificates made for this example: leaf(), intermediate(), root()
#include <chrono>
#include <print>
#include <vector>
#include <vtr/x509-crypto/chain.hpp>

namespace x509 = vtr::x509;
namespace x509_crypto = vtr::x509_crypto;
using namespace std::chrono;

int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  if (!root)
    return 1;
  const auto check = [&](x509::bytes server) {
    const x509::bytes sent[] = {server, x509::example::intermediate()};
    const sys_days now = 2026y / December / 24; // a program asks its clock
    // Every algorithm, without the <...>. This program needs one, and links no other.
    const auto answer = x509_crypto::verify_chain_for<x509_crypto::algorithms::ecdsa_p256>(
        "www.example.com", sent, {&*root, 1}, now);
    return answer ? "good" : x509::to_string(answer.error().why);
  };
  std::println("as the server sent it: {}", check(x509::example::leaf()));
  const auto leaf = x509::example::leaf();
  std::vector<std::byte> forged(leaf.begin(), leaf.end());
  forged[15] ^= std::byte{1}; // in its serial number
  std::println("with one bit changed: {}", check(forged));
}
```

<!-- output: examples/x509_crypto_first.out -->
```text
as the server sent it: good
with one bit changed: bad_signature
```

They are `algorithms::ecdsa_p256`, `ecdsa_p384`, `ed25519`, `rsa_pkcs1`, `rsa_pss`, joined
with `|`. `chain.hpp` holds three certificates that were made for this example.

What you left out is refused, as `bad_signature`. So look at the whole chain. `openssl
x509 -in some.pem -noout -text` shows two lines that count:

- "Signature Algorithm" says how this one was signed. `sha256WithRSAEncryption` needs
  `rsa_pkcs1`, and `rsassaPss` needs `rsa_pss`.
- For `ecdsa-with-SHA256` it does not say the curve. That is the curve of the key that
  signed: "ASN1 OID" in the certificate above, your trusted one included. `prime256v1` is
  P-256, and `secp384r1` is P-384.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Who signed this bill?

A certificate is also a public key with a name on it. If the plumber's has been on file
for years, it tells whether the holder of that key signed the bill that came today. The
program reads three files, and then asks:

<!-- example: examples/x509_crypto_document.cpp#use -->
```cpp
const x509::certificate& sender = on_file->certificates()[0];
const auto answer = vtr::x509_crypto::signed_by(sender, *bill, *signature);
std::println("{}: {}", argv[2], answer ? "signed" : describe(answer.error()));
```

<!-- output: examples/x509_crypto_document.out -->
```text
$ cat bill.txt
To Ann Miller, bill 17 of 2026-12-24: a new tap, 80 euros
$ x509_crypto_document plumber.pem bill.txt bill.sig
bill.txt: signed
$ x509_crypto_document plumber.pem more.txt bill.sig
more.txt: NOT SIGNED with the key of this certificate
$ x509_crypto_document webserver.pem bill.txt bill.sig
bill.txt: this certificate is not for signing documents, so nothing was checked
$ x509_crypto_document plumber.old bill.txt bill.sig
cannot read plumber.old, or it is empty
```

The signature is what `openssl dgst -sha256 -sign key.pem -out bill.sig bill.txt` writes.
(For a P-384 key it is `-sha384`; an Ed25519 key signs with `openssl pkeyutl -sign
-rawin`.) You name no algorithm: there is one for each kind of key. The header is
`<vtr/x509-crypto/signed_by.hpp>`.

- **A certificate can say what it is for, and `signed_by` looks.** One for a web server is
  refused, though the key fits: whoever runs the server should not sign bills by it. A
  certificate that says nothing may sign.
- **Nothing else of the certificate is looked at:** not its own signature, its name, its
  dates, or whether it was withdrawn. Whoever can change your file decides who signed.
- **It must not come with the bill.** Then it proves that the sender of the bill signed
  the bill. `verify_chain_for` does not help there: it answers for a server's name, not
  for a person or a firm.
- **A thief's bills are "signed" as well.** Nothing here notices a stolen key. The plumber
  has to tell you, and you take the certificate off the file.
- **Ask for a text that says enough:** whom it is for, a number and a date. A bill to your
  neighbour is signed as well, and so is last year's.
- **Remember the numbers you have paid, not the signatures.** From one good signature
  anybody can make a second one for the same text.

`sender.not_before` and `sender.not_after` are seconds since 1970, UTC, and both belong to
the time in which it is valid. Whether it was valid when the bill was signed, only the
date in the bill can say, and the plumber wrote that.

## When it goes wrong

| What you see | Why | What to do |
|---|---|---|
| `bad_signature` from `verify_chain_for` | another key signed it, or a bit differs; or the algorithm was left out | treat it as a lie, once the call without `<...>` has said the same |
| `unsupported_signature_algorithm`, `unsupported_public_key` | an algorithm that none of the three libraries has: SHA-1, P-521, RSA under 2048 or over 4096 bits | get another certificate |
| `bad_reference_identity` | the host is no name and no address, such as `https://example.com` | give the name alone |
| "NOT SIGNED with the key of this certificate" | the text, the key or the signature is another one, down to a line end; or it was signed with another algorithm than the key's one | compare the file with the one that was signed |
| "this certificate is not for signing documents, ..." | it lists what it is for, and this is not among it | ask for a certificate for signing |
| "the key of this certificate is of a kind that cannot be checked here" | nothing was checked, and nothing is said about the text | OpenSSL may know the key |
| signatures of 64 bytes for P-256 are refused | that is the short form of JSON Web Tokens; certificates use DER | `crypto::ecdsa_p256_sha256::verify_raw` takes the short one |
| a time does not compile | it has milliseconds, or is of another clock | `floor<seconds>(system_clock::now())` |

Checking takes a different time for different inputs. Keys and signatures are public; do
not use it where the text has to stay secret from somebody who can measure. One P-256
signature takes 0.75 ms on a laptop of 2014, and the chain above 1.5 ms
([measured](../x509/README.md#benchmarks)). One call checks at most 32.

## Testing your program

Change one bit of the text, of the signature or of a certificate that the other side sent,
and see it refused. A program that looks at no answer passes every test with good
certificates. A changed bit in a certificate that you trust, the one on file or your
root, may go unnoticed: nobody vouches for those but you.

For a signature that you did not make yourself, ask OpenSSL. These three commands make a
key, a certificate and a signature, and the program above takes the files as they are:

- `openssl ecparam -name prime256v1 -genkey -noout -out key.pem`
- `openssl req -x509 -key key.pem -subj /CN=plumber.example -days 30 -out plumber.pem`
- `openssl dgst -sha256 -sign key.pem -out bill.sig bill.txt`

`openssl genrsa -out key.pem 2048` makes an RSA key instead.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Each question is one call, and no algorithm is yours to choose. What is missing is
somebody outside who has looked, and the certificates that were withdrawn.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- "It does not ask whether a certificate was withdrawn, either" breaks 4: a stolen key is
  good until its certificate expires.
- Held by the release check: `tests/verifier_test.cpp`.
