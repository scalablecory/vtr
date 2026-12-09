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
