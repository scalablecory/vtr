# Scratch: `net::machine` (decision 0261, slice 5)

Removed before the report. The brief is in `build/brief.md` of the worktree.

- `net::machine<Card, Board>` in `libraries/net/net-config/`, a header of its own. A *board*
  has what a network has below the card: `loop()`, `entropy()`, `poll()`, `wait()`. A *card*
  is a packet device made from a board and the pool of frames.
- `net::run` starts and ends what such a network does beside the program (two optional
  members, `start` and `leave`); no overload, no copy of `run`.
- `net::connect_error` and `web::error` learn `no_cable`, `no_address`, `no_name_server`,
  which a network tells by an optional member `trouble()`.
- A cable that is out ends every connection at once: a function of its own in `netstack`
  (`stack::end_connections`), since IPv6 connections outlive an address there.
- The machine reaches itself (the contract asks for it): frames to a neighbor that is nobody
  are turned round below the stack; made at the first use.
- Twins: a board and a card in `libraries/net/net-config-testing/`, over the office.
- The fridge's image: a directory under `examples/`.

Order: items 1 to 7 of the brief.
