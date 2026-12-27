# formats

Data formats that are neither networking nor storage: text and binary formats a program
reads and writes whatever carries them, such as JSON (later CBOR and the like)
([decision 0109](../../design/decisions/0109-json-reader-and-writer.md)). Encodings such as
UTF-8 or base64 are not this area.
Every library here is portable and freestanding, allocates nothing (buffers belong to the
caller) and treats its input as untrusted.

| Library | What it is for |
|---|---|
| [`json`](json/README.md) | A pull reader and a streaming writer for JSON (RFC 8259), exact numbers, RFC 6901 pointers to the reader's position |
| [`qr`](qr/README.md) | QR codes (ISO/IEC 18004) for a link or an address, at run time on the stack or built while compiling |

## How they depend on each other

`json` and `qr` each need only `core`. Protocols use these libraries through adapter
targets of their own (`web`'s JSON binding), never the other way round.
