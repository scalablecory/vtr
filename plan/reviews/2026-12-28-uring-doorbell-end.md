# A doorbell that goes while its read is in the kernel

Index: ids `UDB-`. Subject: `uring::doorbell`: its end while a wait is pending.

- Date: 2026-12-28
- Reviewed commit: `a9f01f090`
- Scope: `hal/linux/uring/include/vtr/uring/doorbell.hpp`, read for the design of decision
  0283 (a task that awaits what another thread sends). Not a review of `uring`.
- Method: reading, and three scratch programs outside the tree.

## Findings

### UDB-1: the kernel may write into a doorbell that is gone (plausible, never seen)

`wait()` lends the kernel the doorbell's own eight bytes, `vtr::lease::borrow(buf_)`. A
borrowed lease gives nothing back and keeps nothing alive. When the doorbell is destroyed
while a wait is pending, the task that waited is told `canceled`, but the read may still
be in the kernel, and a ring that crosses with the end lets it finish: eight bytes are
then written where the doorbell was. The header says that producers are counted out first,
and that the doorbell does not move while a wait is pending. It does not say that it may
not be destroyed then.

What was tried: the waiting task and the doorbell were destroyed, their place filled with
0xaa, the ring polled, and the place looked at (WSL2, Linux 6.18):

| Ring | Rung before the end | Ends tried | Late writes |
|---|---|---|---|
| the default flags | no, and by the same thread | 1 of each | 0 |
| a queue of one entry, full when the doorbell went | by the same thread | 1 | 0 |
| the flags for cooperative and deferred task work refused | no | 1000 | 0 |
| the same flags refused | by another thread, whose call had returned | 1000 | 0 |

Not tried: a ring that is still under way while the doorbell goes, and a kernel that does
not have those flags. By reading, a late write needs a kernel that finishes the read
without waiting for the ring's owner, which the default flags ask it not to do. So it is a
gap in the contract first.

Possible repairs: read into memory that the ring's operation slot owns, as a pool's lease
would be, and copy the count out at completion; or a sentence in the header that a wait
has to have ended before the doorbell goes. Decision 0283's listener waits for that
itself.
