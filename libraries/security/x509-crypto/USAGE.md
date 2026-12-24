# x509-crypto: was this certificate really signed, and this bill?

A certificate says "I am www.example.com". A signature under it says who believes that.
[`x509`](../x509/USAGE.md) reads certificates and finds the way from a server to somebody
you trust, but it can do no arithmetic. This small library does it, with
[`crypto`](../crypto/USAGE.md): one object that you hand to `x509::verify_chain`.

**To protect something that matters, take [OpenSSL](https://docs.openssl.org/) today.** It
does this and `x509`'s part together, many people have examined it for many years, and
your system keeps it up to date.

**No outsider has examined this library, nor the two under it.** It is one short file,
written by Claude, an AI model, to close a gap that the [review of
2026-12-11](../../../plan/reviews/2026-12-11-p10-crypto-x509.md) had found in the other
two; that review has not seen these lines. In the tests OpenSSL is asked the same
questions, and gives the same answers. [What `crypto` promises, and what it does
not](../crypto/USAGE.md), decides what this is worth.

What it is for: programs with no OpenSSL below them, such as this repository's TLS on a
machine that boots without an operating system.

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

`chain.hpp` holds three certificates that were made for this example. What `verify_chain`
needs to be worth something, the right name, time and list of trusted ones, is in
[`x509`'s guide](../x509/USAGE.md#is-this-the-server-i-asked-for). Neither says that the
server has the key: TLS lets it prove that.

Link `vtr::x509-crypto`; the other two come with it.

### Only the algorithms that you need

`verifier` knows them all: ECDSA with P-256 and P-384, Ed25519, and RSA in both forms.
That is the one for the servers of the world. If all certificates are your own, name what
they use, as above, and the program links nothing else. Several are joined with `|`:
`basic_verifier<algorithms::ecdsa_p256 | algorithms::rsa_pkcs1>`.

A certificate with an algorithm that you left out is refused, as `bad_signature`. So look
at the whole chain, not only at the server's own: the authority above it often signs with
another. `openssl x509 -inform DER -in some.der -noout -text` shows it as "Signature
Algorithm".

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Who signed this bill?

A certificate is also a public key with a name on it. If the sender's has been on file for
years, it tells whether that sender signed the bill that came today:

<!-- example: examples/x509_crypto_document.cpp#check -->
```cpp
// `on_file` came from the sender himself, not with the bill. The signature is ECDSA with
// SHA-256 in DER, as `openssl dgst -sha256 -sign` writes it.
bool signed_by(x509::bytes on_file, std::string_view bill, x509::bytes signature) {
  const auto sender = x509::parse(on_file);
  constexpr vtr::x509_crypto::verifier signatures;
  return sender && signatures.verify(x509::signature_algorithm::ecdsa_sha256, sender->key,
                                     bytes(bill), signature);
}
```

<!-- output: examples/x509_crypto_document.out -->
```text
A new tap: 80 euros: signed
A new tap: 800 euros: NOT SIGNED
```

- **Where the certificate came from is everything.** One that comes with the bill proves
  that the sender of the bill signed the bill. If it has to come along, check it first
  with `verify_chain`.
- **The algorithm is fixed by you, not by the message.** A key of another kind gives
  `false`.
- **Only what is signed is proven.** A bill of last year is as well signed as one of
  today: put a number and a date into the text, and look whether that number was paid.
- **`signed_by` does not look at the dates of the certificate.** `sender->not_before` and
  `not_after` are there, in seconds since 1970.

The program that this comes from makes its own key and signs, with
[`own_certificate.hpp`](../x509/USAGE.md#a-certificate-of-its-own-for-a-device).

## When it goes wrong

| What you see | Why | What to do |
|---|---|---|
| `verify` returns `false` | the text, the key or the signature is another one, or the algorithm does not fit the key or was left out | treat it as a lie; it does not say which |
| `bad_signature` from `verify_chain` | the same, for one certificate of the chain | try `verifier` instead of your own choice: if that works, an algorithm was missing |
| signatures of 64 bytes for P-256 are refused | that is the short form of JSON Web Tokens; certificates use DER | `crypto::ecdsa_p256_sha256::verify_raw` takes the short one |

Checking takes a different time for different inputs. They are all public here; never give
it something secret. One signature takes 0.75 ms on a laptop of 2014, and the chain above
1.5 ms ([measured](../x509/README.md#benchmarks)).

## Testing your program

Change one bit of something that was right, as the first program does, and see it refused.
A verifier that always says yes passes every test with good certificates. For a signature
that you did not make yourself, ask OpenSSL. These three commands make a key, a
certificate and a signature:

- `openssl ecparam -name prime256v1 -genkey -noout -out key.pem`
- `openssl req -x509 -key key.pem -subj /CN=plumber.example -days 30 -outform DER -out plumber.der`
- `openssl dgst -sha256 -sign key.pem -out bill.sig bill.txt`

`signed_by` takes `plumber.der`, the text of `bill.txt` and `bill.sig` as they are.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Its one object fits into `verify_chain` and needs no thought. For anything else than a
chain you still have to know too much.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- "Not independently reviewed" breaks 4: nobody should trust it with something that
  matters. Wanted: a review by people who do this for a living.
- `return sender && signatures.verify(x509::signature_algorithm::ecdsa_sha256, sender->key,`
  breaks 5: the caller has to name the one algorithm that goes with the key. Wanted:
  `x509_crypto::signed_by(certificate, text, signature)`, which chooses it by the key.
- `std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }`
  breaks 1: wanted functions that take text as it is.
- `constexpr vtr::x509_crypto::verifier signatures;` breaks 1: it holds nothing, and a
  program has to make one all the same. Wanted: `verify_chain` that takes this one when it
  is not told another.
