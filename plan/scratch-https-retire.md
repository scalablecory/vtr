Scratch plan (removed before the report): 12g (c), examples/https and https_server.

1. Decide: retire examples/https onto web_host::https_server with h1_h2, or record why it
   stays separate.
2. If it stays: move its HTTP/2 onto the shared connection pool (drop h2_request_buffers,
   h2_conn_buffers and the h2-only pool), as web-host did; record the reason in the plan
   and its README.
3. Tests, mutations, gate, footprint, merge main, report.
