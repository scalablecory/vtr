# hosted-http-client

`http::client` over `uring::tcp_stream`: a GET with a prepared request (decision 0028),
the response's status to stderr and its body to stdout.

```sh
hosted_http_client 127.0.0.1 8080 /path [host]
hosted_http_client --self-test
```

`--self-test` serves on loopback in the same process (an `http::serve` greeter) and fetches
from it twice on one connection, the second request with a body; ctest runs it as
`hosted_http_client_runs`. The address is an IPv4 literal: name resolution is not part of
this example.

The fetch, the origin and the exchange are `client_app.hpp`'s, generic over the stream.
`sim.cpp` (ctest `hosted_http_client_sim`, label `sim`) is the simulated twin: the same
exchange between two native-stack hosts in the simulator, once on a clean link and over
six seeds of 5% loss, 5% duplication and 300 us of jitter (reordering), with a body of
nine segments; every exchange completes with the right answers on one connection, and
the faults reach the streams (26 retransmissions and out-of-order segments in all).
Mutation: the fetch returning before the body fails it.
