# Self-review: QUIC and HTTP/3 leftovers (trailers, P11T-12, WR-T7, rebind; ECN not started)

## 1. Header

- 2026-12-24. Phase 11's QUIC and HTTP/3 batch: HTTP/3 trailers both ways, P11T-12
  (quic_hq's refusal past its slots), ECN, the runner's rebind-port and rebind-addr,
  WR-T7 (fuzz targets on an established connection and on the HTTP/3 server), and
  handshakeloss and handshakecorruption if time remained.
- Branch `worktree-agent-a88a5f565aff4ad08`, from main aa98559f7. Merged as 4412a2da7.
- The lead's notes: the intent review says it serves, with no findings. It surfaced two
  choices. ECN was skipped although the brief ranked it above items 4 and 5. The new
  advertised receive size is set only in `quic_hq`, so hello-web's HTTP/3 host still
  advertises 1200; the lead carries that into a later batch.

## 2. Process

- **ECN.** The brief put it third. I put it last once trailers showed how long one item
  takes, and then did not start it. The order I chose finished four items and left one
  untouched, rather than five half-done. That is what the "much bigger than expected"
  rule asks for. But the decision came late, and on a guess. I should have sized ECN at
  the start: a grep for a TOS or codepoint field in `io::datagram_socket`, uring and the
  native IP layer (a minute). It finds none, and that makes ECN an interface change
  across three implementations and their callers. Then I could have told the lead at
  once that ECN was a batch of its own, instead of reporting it skipped at the end.
- **rebind.** The quickest path was the one I took late: keep the runner's logs, look at
  the client's capture with tshark, then run the same case between two peers as a
  reference. The reference run (ngtcp2 client against ngtcp2 server) found the cause in
  one comparison. It should have been the first step for any "the peer logs show it
  answered" finding: a peer-against-peer run tells a runner limitation apart from ours
  within a minute.
- **Fuzz targets.** I wrote each target, then probed what its seeds reached with
  temporary `PROBE` printfs, three rounds per target. Each round found a real design
  problem:
  - `run_until` jumps the clock to the idle timeout, so every later record met a closed
    connection;
  - a side's acknowledgements of packets its peer never sent closed that peer;
  - `packet_key` cannot be copied, which breaks a key update.

  Writing a seed-reach check into the target from the start (a coverage line per seed,
  printed under an environment variable) would have shortened those rounds.

## 3. Inefficiency

- The first `interop_runner.py` run timed out at its 55 s case limit and kept no logs:
  the tool copies logs only after a verdict. I wrote a scratch wrapper that raises
  `CASE_SECONDS` (`scratchpad/quic/long_case.py`). The next run took 22 s. The case's
  time varies from 22 to 43 s, so the 55 s limit leaves little room.
- The gate took 20 min 45 s, 11 min 53 s of it the linux-gcc quic test step. That step
  includes the 40 interop-runner cases. A gate on a quic change thereby runs all 40
  Docker cases, which I had already run one by one for the cases this batch touched.
- The closing quic mutation run took 1133 s. Of its 102 entries, 96 were selected as
  "helper" because I added `settle` to `harness.hpp` and moved `seal_packet`. No
  existing oracle calls either, so the run could not change a verdict.
- `sleep N; cat` waits on background jobs: I used a few before switching to
  `tools/wait.py`. Each cost a turn.

## 4. Rework

- The trailer frame-order test broke because my change made a second HEADERS with
  pseudo-headers a stream error. The test was fixed to send a valid trailer section.
- The uppercase-name trailer case failed because the fixture's QPACK encoder lowercases
  names. I hand-built the section instead.
- quic_hq's crowd client opened only four streams. The client keeps slots in reserve for
  the server's streams; setting `max_streams_bidi` and `max_streams_uni` to 0 on the
  crowd's config fixed it. The cause was a wrong assumption about `open_stream`'s
  reservation.
- A surviving mutant showed that `pseudo()` duplicated `valid_name` (which refuses `:`),
  so the check was removed. A duplicated `from` made another http3 spec entry
  ambiguous, and `--check-spec` caught it.
- The fuzz targets' three rounds of seed probing, described in section 2, and the
  short-name rename of `h` (lint, 75 lines of reach).
- `ci.sh deps` failed after the first merge: `boards.py` reported
  `platforms/support/hyperv-x86_64.md` stale because http3 and quic had changed since
  their hardware test. Nothing told me before deps that a library change regenerates a
  board page.

## 5. The work product

- **The receive limit.** `config::max_udp_payload_size` is the right shape: a receive
  limit apart from the send size. But the caller has to know its receive buffers' size.
  `quic::driver` knows its pool's buffer size, so it could set or check the limit itself.
  That would close the gap the intent review found: hello-web's HTTP/3 host still
  advertises 1200. Worth doing in the batch that takes that gap.
- **`http3_server_fuzz`.** It answers with a fixed body and two fixed trailers. The
  input selects only how a request is answered, not the response's fields. Response
  encoding is less fuzzed than request decoding.
- **The partial in `quic_connection_fuzz`** (each side's own datagrams dropped) is
  inherent to injecting packet numbers. A target that sealed packets with the sender's
  real next packet number would keep both sides talking. That needs the connection's
  next packet number, which is not exposed. Not worth doing now.
- **Trailers.** The trailers in http3's `response_stream` (four inline, then
  `response_more`) mirror `add_trailer` in http's `detail/server_response.hpp` and
  http2's `detail/server_stream.hpp`. The code is not shared, and no comment names the
  others: the "mirrored in" comment rule wants one. A small fix for the next http3
  change.

## 6. Scripts and tools

- `interop_runner.py --keep-on-timeout` (or `--case-seconds S`): keep the logs when a
  case runs over its limit. That would have saved one rerun and the scratch wrapper.
- `interop_runner.py --reference CLIENT SERVER CASE`: a peer-against-peer run with the
  logs kept. My scratch `peer_pair.py` did this by rewriting the DRIVE string; it settled
  both rebind causes.
- `tools/interop/capture.py LOGDIR [--side client|server] [--frames N-M]`: tshark over
  the runner's pcap with its keylog, giving one line per packet (direction, packet
  number, frame types, decryption error). I typed that tshark command five times, each
  with a different field list.
- `mutate.py --since main`: an entry selected only because its oracle includes a header
  whose changed lines it never reaches could be skipped. A changed header that adds a
  new member function nothing calls cannot change any verdict.
- A fuzz-target seed reach report: `campaign.py --seed-reach TARGET`, giving each seed's
  coverage edges. It would replace the PROBE printf rounds.

## 7. Instructions

- The brief's item 3 says "then quic_runner_ngtcp2_ecn passes, or the peer's reason is
  recorded". It does not say the I/O interface has no codepoint at all. A brief item
  that needs an interface change across three implementations could say so, or be a
  batch of its own: the brief was written before anyone checked the interface.
- "Run a new fuzz target for real at its first commit ... Its first run in a worktree
  builds the whole linux-fuzz tree (about 30 minutes)". Here the campaign built only the
  two targets named and took about 5 minutes. The 30-minute warning made me order work
  around a cost that did not come.
- Nothing told me a library change can make a board support page stale. `ci.sh deps`
  found it only after the merge. The "before you report" list could name
  `tools/boards.py check` after a change to a library an image links.

## 8. Recommendations

- script: `interop_runner.py` keeps logs on a timeout and gains a peer-against-peer
  reference mode.
- script: `tools/interop/capture.py`, a decrypted per-packet summary of a runner case's
  capture.
- skill: `debug-network` (or a QUIC interop section): for a runner finding where the
  peer's log shows the right answer, run the case between two peers first.
- prompt: size a brief item's interface dependencies before ranking it; an item that
  needs an I/O concept change is a batch of its own.
- rule: a library change that an image links runs `tools/boards.py check` before the
  report.
- rule: correct the fuzz campaign's 30-minute first-build note: only the named targets
  are built.
- code: `quic::driver` sets or checks `config::max_udp_payload_size` from its pool's
  buffer size, so every host advertises what it receives (hello-web's HTTP/3 host
  included).
- code: http3's trailer storage in `response_stream` names its http and http2
  counterparts ("mirrored in").
