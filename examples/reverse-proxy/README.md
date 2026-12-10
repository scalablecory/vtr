# reverse-proxy

An `http::serve` server whose streaming handler forwards each request to an upstream with
an `http::client` (a connection per request), then the response back.

Bodies go through without an intermediate copy: each request body piece is borrowed from
the server's connection buffer and sent from there (`client::write_borrowed`), each
response body piece is borrowed from the client's buffer and sent from there
(`response_stream::write_borrowed`). Pieces small enough to share a send with others are
coalesced into a send buffer instead (one copy, fewer sends). The kernel still copies on
send: io_uring sends from user memory without a registered-buffer zero-copy path here.

Connection-specific fields (RFC 9110 7.6.1), and those the request's Connection field
names, are not forwarded; end-to-end fields are, up to the client's limit of 8 per
request and its head size: a request with more is answered 502 rather than forwarded
without some. Upstream failures before the response starts answer 502 and close; an
upstream body cut short is cut short downstream too (`response_stream::abort()`: no last
chunk, the declared length unmet). An upstream body may take 5 minutes.

Not done: one upstream connection per request (no upstream pool).

```sh
reverse_proxy 8080 127.0.0.1 9090
reverse_proxy --self-test
```

`--self-test` runs an origin, the proxy and a client in one process on loopback: a GET, a
100 KB upload and a 200 KB download through the proxy (ctest `reverse_proxy_runs`).

The handler, the origin and the self test are `proxy_app.hpp`'s, generic over the
upstream connector and the timers. `sim.cpp` (ctest `reverse_proxy_sim`, label `sim`) is
the simulated twin: the origin, the proxy and a client as three native-stack hosts in the
simulator. The self test passes on a clean link and over four seeds of 2% loss, 2%
duplication and 300 us of jitter. The smuggling regression (Content-Length with
Transfer-Encoding) and a field value with a bare CR are each answered 400 at the proxy,
and nothing reaches the origin. Mutations: removing the parser's CL+TE refusal and its
field-value check each fail a test.
