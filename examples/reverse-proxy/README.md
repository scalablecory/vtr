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
without some. The response's fields are filtered the same way, Content-Type included.
Upstream failures before the response starts answer 502 and close: a refused or
unanswered connect (bounded by `connect_timeout`, 10 s, counted in `connect_timeouts`),
a failed request, a bad response head, and a 101 (no upgraded bytes are forwarded). An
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
and nothing reaches the origin. The failure paths (M3 review M3N-9): a refused upstream,
an upstream host that never answers (given up at `connect_timeout`), an upstream 101,
each answered 502; a request field named in Connection does not reach the origin.
Mutations: removing the parser's CL+TE refusal and its field-value check, the connect's
cancel token, the 101 refusal and the Connection filter on requests each fail a test.
Untested: the response side's Connection filter (the origin, an `http` server, cannot
send a Connection field naming others); it is the same function as the request side's.
