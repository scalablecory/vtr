# gap-review: Protocols and features that fit but are not planned

- Status: active
- Started: 2026-12-11, from f15353ac
- Worktree: ~/.worktrees/vtr/gap-review

## Request
The owner, 2026-12-11: "I want you to review the project's collection of libraries. are
there any protocols or features that are a natural fit but not in the plan yet?" Then:
"create a git-cow worktree. lets create a review document with this. try to organize your
thoughts well in it." Then: "add to it: Thread, Bluetooth, Meshtastic, MeshCore".

## Scope
A review document, `plan/reviews/2026-12-11-gaps.md`: what the open phases, the
architecture proposal and the library READMEs imply or promise that no phase carries,
with evidence, dependencies, a suggested home and an order. No code, no decision
records, no edits to `PLAN.md` or the phase files: every finding is a proposal for the
owner to place, start as its own branch, or rule out.

Roadmap items the findings touch (none is changed here): phase 10's `tls` state machines
and `crypto` (GAP-1, GAP-6, GAP-8), phase 11's WebSockets, negotiation and pooling
(GAP-3, GAP-4, GAP-16), phase 12's `web` and operability lines (GAP-10, GAP-18, GAP-19),
phase 13 (GAP-1, GAP-2), phase 13b's gadget mode and GEM timestamps (GAP-2, GAP-15), phase 15's Bluetooth transport and device firmware record (GAP-22,
GAP-23).

## Work items
- [x] The review document, GAP-1 to GAP-20 (2026-12-11). Document-level only: plan
      files, architecture sections 5, 8, 10.6 and 12, READMEs; no source read.
- [x] Section F, radio networks, GAP-21 to GAP-25 (2026-12-11): shared foundations,
      Bluetooth LE, Thread, MeshCore; Meshtastic (GAP-24) ruled out by the owner as
      unfriendly to interoperability.
- [ ] untested: section F's protocol facts, licences and trademarks (from memory; each
      finding lists what to verify before it becomes a plan item).
- [ ] untested: GAP-6's claim that ML-KEM's TLS code points are settled (from memory;
      check IANA and the draft before acting on it).
- [ ] The owner's disposition of each finding (the review's "Questions for the owner").
- [ ] Per the disposition: items added to phases at the close, or branches started.

## Decisions
None written. GAP-9 (a compression library's area), GAP-13 (interface model) and GAP-19
(image signing) would each need a record before work starts.

## Changes to shared rules
None.

## Open questions
The five in the review document's last section: phase 10 additions now (GAP-1, GAP-8);
PTP in phase 13 (GAP-2); compression and JSON as phase items or branches (GAP-9,
GAP-10); multiple interfaces before phase 15 (GAP-13); MQTT, CoAP and microVMs in scope
(GAP-17, GAP-20); which radio networks are in scope and in what order (section F);
whether third-party co-processor firmware and test peers are acceptable for them.

## Log
- 2026-12-11: review written from the plan, the architecture proposal and the READMEs.
  Twenty findings in five groups; the two with consequences for work in progress are
  NTS's needs from `tls` and `crypto` (exporters, AES-SIV) and QUIC's need for a TLS
  handshake that is not tied to the record layer.
- 2026-12-11: section F added at the owner's request. The four radio networks share
  foundations (a packet-radio contract, a simulated radio medium, AES-CCM, CMAC and
  CTR, 6LoWPAN, a protobuf codec, an SX126x driver), written as GAP-21 so they are
  counted once. Thread makes CoAP and multiple interfaces prerequisites and is the
  only finding that needs DTLS.
- 2026-12-11: the owner: "skip Meshtastic. Put a note that it is deemed unfriendly to
  interop." GAP-24 is now an out-of-scope record, listed in the review's "Excluded"
  table; the protobuf codec and AES-CTR it alone needed left GAP-21.
- 2026-12-11: the owner set a first goal for Bluetooth: "Debug UART over Bluetooth,
  and a hosted page over HTTP that returns a page that uses WebBLE. the idea is a
  client will go to the website, open the page, and connect to the device over BLE,
  and see a debug log." Written under GAP-22 with the stack slice it needs, the order
  of targets and work items. Found while writing it: Web Bluetooth needs a secure
  context, so a page served by the device over plain HTTP on the LAN cannot use it;
  `localhost`, HTTPS or a public host of the static page can. Asked as question 8.
- 2026-12-11: the owner answered: "the device is serving the page. this means it also
  establishes itself via ethernet/dhcp/mdns. unpaired, unencrypted is what i want."
  The goal's section now describes that composition (the M1 bring-up plus a BLE
  peripheral, as a new example) and records no pairing as chosen. The secure-context
  rule therefore applies to the chosen setup; the section lists the routes (a browser
  setting on plain HTTP now, HTTPS after M4) and recommends the first. What remains
  of question 8 is whether that browser setting is acceptable.
- 2026-12-11: the owner: "move to HTTPS with a self-signed cert." Recorded as decided,
  over the review's recommendation of the browser flag. The goal now depends on M4
  (TLS server, HTTPS integration) and on a source for the certificate, which no phase
  plans; the first work item is a browser check that a self-signed page is offered
  Web Bluetooth at all.
