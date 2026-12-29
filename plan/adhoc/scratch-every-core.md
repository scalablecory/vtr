# web::serve on every core: scratch plan

Phase 12r batches 7 and 8, decision 0285 item 9; decision number 0289 is kept for it.
Removed in a commit before the last report.

## Order

1. Experiments, outside the tree: does `SO_REUSEPORT` allow an exclusive first bind on
   Linux, and how unevenly does it divide; does `SIO_CPU_AFFINITY` divide loopback
   datagrams on Windows; can a socket that `AcceptEx` accepted join another thread's port.
2. The design, below, read by somebody who has only the owner's words and the design.
3. Report to the lead; nothing is built before the answer.
4. Every core on Linux, HTTP/1.1 and HTTPS. Then Windows. Then HTTP/2 and h2c. Then HTTP/3,
   after the many-connections worker's QUIC has landed. Each a hand-over with its twin.

## State

Step 1 under way.
