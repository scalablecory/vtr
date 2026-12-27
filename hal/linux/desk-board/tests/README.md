# desk-board's tests

## The troubles of a desk

`desk_board_troubles.py PROGRAM --all` runs the guide's plant pot through these, each in a
network namespace of its own with dnsmasq, all at the same time (a minute). The test
`desk_board_troubles_netns` runs 25 of the 30, without the long ones (marked "by hand").
After each, the pot answers a stranger again, and ends after Ctrl-C.

Taken on 2026-12-27, on Linux 6.18 with dnsmasq's default lease of an hour:

| The trouble | What the pot did |
|---|---|
| no `tap0` at the start | ends with 1, names it and the command that makes it |
| `tap0` down at the start | ends with 1 and the command that turns it on |
| another program has `tap0` | ends with 1, names that program and how to end it |
| that program was stopped with Ctrl-Z | the same, and the advice wakes it so that it ends |
| the user may not open `/dev/net/tun` | ends with 1 and the command that allows it |
| down for 0.5, 2 and 5 s | answers 0.1 s after its return, same address |
| down for 12 s; 40 s by hand | answers 6.7 s after, same address |
| cable out for 12 s; 40 s by hand | answers 5.6 s after, same address |
| deleted and made again after 0.5 and 2 s | same address; answers 0.1 and 0.2 s after who asks at once, and 5.1 s after who asks a second later (by hand): the pot still has the old device's hardware address |
| deleted and made again after 12 s; 40 s by hand | answers 5.6 and 6.7 s after, same address |
| made again, but another program takes it first | says once who; goes on when that one ends |
| the server comes 2 s late | answers 8.5 s after it is there |
| the server comes 15 and 40 s late, by hand | answers 18.8 and 24.9 s after it is there |
| no server | waits, and says so once |
| the server has no address left | waits; answers 7.7 s after there is one |
| the server restarts with other addresses, cable out for 12 s | moves to a new address |
| Ctrl-C while it serves | ends in 0.1 s, the address is given back |
| Ctrl-C while its new address is checked | ends in 6.0 s, the address is given back |
| Ctrl-C while a visitor has begun to ask | ends in 6.1 s, the address is given back |
| Ctrl-C with the cable out, the device down or deleted, the server gone | ends in 0.1 s |

The 5 to 7 s are the check that nobody else has the address (RFC 5227), and the longer
ones a DHCP client's pauses between its questions (RFC 2131 4.1).

Not tried: a device that belongs to another user, which needs a second user; its
sentence is tested alone.
