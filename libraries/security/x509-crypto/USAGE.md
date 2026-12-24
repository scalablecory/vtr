# x509-crypto: was this certificate really signed, and this bill?

A certificate says "I am www.example.com". A signature under it says who believes that.
[`x509`](../x509/USAGE.md) reads certificates and finds the way from a server to somebody
you trust, but it can do no arithmetic. This small library does it, with
[`crypto`](../crypto/USAGE.md): one object that you hand to `x509::verify_chain`.

**To protect something that matters, take [OpenSSL](https://docs.openssl.org/) today.** It
does this and `x509`'s part together, it finds out by itself which algorithm a key needs,
and many people have examined it for many years.

**No outsider has examined this library, nor the two under it.** It is one short file,
written by Claude, an AI model, to close a gap that the [review of
2026-12-11](../../../plan/reviews/2026-12-11-p10-crypto-x509.md) had found. That review
has not seen these lines, nor much of what the other two are today. Where OpenSSL is
installed, the tests ask it about the same signatures, and it agrees. They do not ask it
about broken keys. [What `crypto` promises, and what it does not](../crypto/USAGE.md),
decides what this is worth.

What it is for: programs with no OpenSSL below them that check a chain or a signature
without TLS. This repository's TLS has code of its own for it, so only tests and examples
have used this library so far.

## A first program

A server's certificate, the authority that signed it, and one above them whom you trust.
Then the same again with one bit changed:

<!-- example: examples/x509_crypto_first.cpp -->
```cpp
// Is this certificate really signed by somebody I trust? One bit of it is changed to see.
#include "chain.hpp" // certificates made for this example: leaf(), intermediate(), root()
#include <print>
#include <vector>
#include <vtr/x509-crypto/verifier.hpp>
#include <vtr/x509/path.hpp>

namespace x509 = vtr::x509;

int main() {
  const auto root = x509::parse_trust_anchor(x509::example::root()); // whom you believe
  const auto wanted = x509::reference_identity::from_host("www.example.com");
  if (!root || !wanted)
    return 1;

  // Every algorithm: vtr::x509_crypto::verifier. This program needs one, and links no other.
  using namespace vtr::x509_crypto;
  basic_verifier<algorithms::ecdsa_p256> signatures;

  const auto check = [&](x509::bytes server) {
    const x509::bytes sent[] = {server, x509::example::intermediate()};
    const auto now = x509::example::now; // a program asks its clock
    const auto path = x509::verify_chain(sent, std::span(&*root, 1), now, *wanted, signatures);
    return path ? "trusted" : x509::to_string(path.error());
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
as the server sent it: trusted
with one bit changed: bad_signature
```

`chain.hpp` holds three certificates that were made for this example. `verify_chain` is
worth something only with the right name, time and list of trusted ones, and it does not
know which certificates were withdrawn: [`x509`'s
guide](../x509/USAGE.md#is-this-the-server-i-asked-for). It does not show that the server
has the key, either. TLS does.

Link `vtr::x509-crypto`; the other two come with it.

### Only the algorithms that you need

`verifier` knows the five that `x509` knows: ECDSA with the curves P-256 and P-384,
Ed25519, and RSA in its two forms, PKCS#1 v1.5 and PSS. It is the one for the servers of
the world. If all certificates are your own, name what they use, as above, and the program
links nothing else: `algorithms::ecdsa_p256`, `ecdsa_p384`, `ed25519`, `rsa_pkcs1`,
`rsa_pss`, joined with `|`.

What you left out is refused, as `bad_signature`. So look at the whole chain. `openssl
x509 -inform DER -in some.der -noout -text` shows two lines that count:

- "Signature Algorithm" says how this one was signed. `sha256WithRSAEncryption` needs
  `rsa_pkcs1`, and `rsassaPss` needs `rsa_pss`.
- For `ecdsa-with-SHA256` it does not say the curve. That is the curve of the key that
  signed: "ASN1 OID" in the certificate above, your trusted one included. `prime256v1` is
  P-256, and `secp384r1` is P-384.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Who signed this bill?

A certificate is also a public key with a name on it. If the plumber's has been on file
for years, it tells whether the holder of that key signed the bill that came today:

<!-- example: examples/x509_crypto_document.cpp#check -->
```cpp
std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }

// Whether the key in `sender` signed this text. The signature is what
// `openssl dgst -sha256 -sign` writes, for an RSA key or an elliptic one (ECDSA).
[[nodiscard]] bool signed_by(const x509::certificate& sender, std::string_view text,
                             x509::bytes signature) {
  const auto how = sender.key.algorithm == x509::key_algorithm::rsa
                       ? x509::signature_algorithm::rsa_pkcs1_sha256
                       : x509::signature_algorithm::ecdsa_sha256;
  vtr::x509_crypto::verifier signatures;
  return signatures.verify(how, sender.key, bytes(text), signature);
}
```

<!-- example: examples/x509_crypto_document.cpp#use -->
```cpp
int check_bill(x509::bytes on_file, std::string_view bill, x509::bytes signature) {
  const auto sender = x509::parse(on_file); // looks into `on_file`: keep it
  if (!sender) { // your own file is damaged, or it is PEM: not the sender's fault
    std::println(stderr, "the certificate on file: {}", x509::to_string(sender.error()));
    return 2;
  }
  const bool good = signed_by(*sender, bill, signature);
  std::println("{}: {}", bill, good ? "signed" : "NOT SIGNED");
  return good ? 0 : 1;
}
```

<!-- output: examples/x509_crypto_document.out -->
```text
To Ann Miller, bill 17 of 2026-12-24: a new tap, 80 euros: signed
To Ann Miller, bill 17 of 2026-12-24: a new tap, 800 euros: NOT SIGNED
```

- **Only the key is taken from the certificate.** Not looked at are its own signature, its
  name, its dates, what it is allowed to do, and whether it was withdrawn. Whoever can
  change your file decides who signed.
- **It must not come with the bill.** Then it proves that the sender of the bill signed
  the bill. `verify_chain` does not help there: it answers for a server's name, not for a
  person or a firm.
- **A thief's bills are "signed" as well.** Nothing here notices a stolen key. The plumber
  has to tell you, and you take the certificate off the file.
- **Ask for a text that says enough:** whom it is for, a number and a date. A bill to your
  neighbour is signed as well, and so is last year's.
- **Remember the numbers you have paid, not the signatures.** From one good signature
  anybody can make a second one for the same text.

`sender->not_before` and `sender->not_after` are seconds since 1970, UTC, and both belong
to the time in which it is valid. Whether it was valid when the bill was signed, only the
date in the bill can say, and the plumber wrote that.

The headers are `<vtr/x509/certificate.hpp>` and `<vtr/x509-crypto/verifier.hpp>`. The
rest of the program makes a key and signs, with
[`own_certificate.hpp`](../x509/USAGE.md#a-certificate-of-its-own-for-a-device).

## When it goes wrong

| What you see | Why | What to do |
|---|---|---|
| `verify` returns `false` | the text, the key or the signature is another one; or the algorithm does not fit the key, or was left out | treat it as a lie, once the full `verifier` has said the same |
| `bad_signature` from `verify_chain` | the same, for one certificate of the chain | as above |
| `unsupported_signature_algorithm`, `unsupported_public_key` | an algorithm that none of the three libraries has: SHA-1, P-521, RSA under 2048 or over 4096 bits | get another certificate |
| `on file: unexpected_tag` | your own file is PEM, or damaged | [convert it](../x509/USAGE.md#a-first-program) |
| signatures of 64 bytes for P-256 are refused | that is the short form of JSON Web Tokens; certificates use DER | `crypto::ecdsa_p256_sha256::verify_raw` takes the short one |
| `invalid conversion from 'const void*'` | `verify_chain` wants a verifier that is not `const` | leave out the `const` |

Checking takes a different time for different inputs. Keys and signatures are public; do
not use it where the text has to stay secret from somebody who can measure. One P-256
signature takes 0.75 ms on a laptop of 2014, and the chain above 1.5 ms
([measured](../x509/README.md#benchmarks)). One call of `verify_chain` checks at most 32.

## Testing your program

Change one bit of the text, of the signature or of a certificate that the other side sent,
and see it refused. A verifier that always says yes passes every test with good
certificates. A changed bit in a certificate that you trust, the one on file or your
root, may go unnoticed: nobody vouches for those but you.

For a signature that you did not make yourself, ask OpenSSL. These three commands make a
key, a certificate and a signature:

- `openssl ecparam -name prime256v1 -genkey -noout -out key.pem`
- `openssl req -x509 -key key.pem -subj /CN=plumber.example -days 30 -outform DER -out plumber.der`
- `openssl dgst -sha256 -sign key.pem -out bill.sig bill.txt`

`openssl genrsa -out key.pem 2048` makes an RSA key instead. `check_bill` takes
`plumber.der`, the text of `bill.txt` and `bill.sig` as they are.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

For a chain it is one object, and nothing to think about. For anything else you still have
to know too much.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- `[[nodiscard]] bool signed_by(const x509::certificate& sender, std::string_view text,`
  breaks 5: this belongs into the library, with one algorithm fixed for each kind of key,
  and with a look at what the certificate allows.
- `std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }`
  breaks 1: wanted functions that take text as it is.
- `vtr::x509_crypto::verifier signatures;` breaks 1: it holds nothing, and a program has
  to make one all the same, which must not be `const`. Wanted: `verify_chain` that takes
  this one when it is not told another.
- Held by the release check: `tests/verifier_test.cpp`.
