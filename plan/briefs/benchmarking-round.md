# The benchmarking round: the owner's document (2026-12-28)

The owner to the PC's lead, 2026-12-28: "Now that the linux lead has shut down, you have
full ownership of the project until it starts up again. I've done this for a reason: read
[this document]. execute its planning changes, and complete the benchmark tool. Once
you've got it working, only then will the linux lead be woken up again to get its own
baseline on the plan."

The document, unchanged from here to the end but for the level of its headings:

## Plan Reorg

Now that M5 has been realized, I want to look at the entire plan. Lots of additions and modifications have taken place over time, and I want to organize and clean it.

So, I am open to:

- Moving any open tasks to new phases.
- Closing any phases that have completed items already.
- Reorganizing phases and tasks to milestones.

Read the following Milestone M6 -- reorganize and focus the plan with M6 in mind. We may need to complete some things before executing the benchmark fairly, and that is OK. the HTTP/3 limitations are an example of this. Make sure that things worked on during this milestone are towards this goal.

And continue to reorganize past M7, with the goal of again completing features without regressing performance. M7 and beyond should priortize the Raspberry Pi 3B, KVM, and Hyper-V implementations.

Make sure plan docs aren't too big, make sure irrelevant info for old tasks is moved out of the hot files.
Make sure plan docs are consistently structured.

## Milestone M6

My goals for the next milestone is to solidify low-level concepts and improve performance. I want to accomplish this with a specific approach:

1) Develop a benchmark and ensure it and the VTR implementation are able to run appropriately for sustained period without crashing, consuming too much disk space, and so on.
2) Get baseline numbers from both dev machines.
3) Collect traces from both dev machines.
4) Analyze the traces and bucketize them into areas to review for what is spending cycles. Give yourself rich numbers, and give me rich visuals as output.
5) Go optimize those places, and give me a report as output.

When doing this, I expect our lowest-level concepts to solidify: things like buffer management, I/O, streams, http server APIs, how data is used in-situ or copied, and so on. We will make sure these things are designed for highest-perf no matter running on Linux, Windows, or No-OS in KVM and Hyper-V.

Note that design, architecture, usability, flexibility, etc. is still very important here: it is OK for the caller to need to do something a little extra to get the maximum performance, but we must still make those APIs well-designed and easy to use for real-world cases. Consider the showcase sample: it must be all of functional, impressive, easy to communicate, easy to learn, easy to recognize/anticipate by a domain expert.

This is the project's first performance-focused loop. I ask that as it is being executed, notes are taken to allow refinement of the process and ultimately building a general-use skill/instruction/agent set as appropriate to perform a performance loop efficiently even better after this run. I will also ask you to develop and maintain tools to make this work repeatable, consistent, deterministic when possible.

## Benchmark Tool (that you just worked on)

This tool will support:

- Protocols: HTTP/1.1. HTTPS/1.1, HTTP/2, H2C, HTTP/3, H3C.

- Measurement: Latency.
- Measurement: Requests Per Second.
- Measurements: at P50, P90, P99.

- Load: uncapped requests per second (to test an overloaded server. made to understand throughput scalability)
- Load: capped requests per second (to test a server at 25% CPU usage, 50% CPU usage, 75% CPU usage. made to understand latency scalability)
- Load: configurable concurrent connections.
- Load: configurable concurrent requests per connection. For HTTP/1 this is like a pipeline depth, for HTTP/2 and HTTP/3 these are concurrent streams.

We will need three servers with the same implementation (in C++, C#, and Rust)

- Platform: VTR (Windows, Linux, Hyper-V No-OS)
- Platform: Tokio (Windows, Linux)
- Platform: ASP.NET Core (Windows, Linux)

VTR implementation should be multi-threaded to use every core on the machine, in all three.

The scenario will be 5-10 REST APIs. A realistic API set. One of the APIs is to login and receive a bearer token, the other APIs use the token. The token is looked up in memcached, then in Postgres. Data is stored and retrieved from Postgres.

There should also be a scenario for each TechEmpower benchmark.

The tool will become our primary suite to compare performance against other implementations.
The tool will become our primary suite to collect traces from for optimization.
