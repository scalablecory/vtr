# SmartVektor self-review

- Document type: self-review
- Date: 2026-12-11
- Author: Codex, the agent that performed the work
- Owning plan: [smartvektor-patents](smartvektor-patents.md)
- Reviewed revision: `ce5314a`

The owner requested a record of the two retrospective responses below. Their
response text is preserved verbatim. These are the author's assessments and
recommendations, not an independent adversarial review, accepted architecture
decisions, or evidence that the suggested code changes have been implemented.

## Development approach

Owner question:

> now that you've gone through all this development, is there anything you wish you did differently?

Response:

Yes. **I should have built the smallest executable model much earlier.**

- **I let missing hardware become a stopping condition.** It should have limited hardware-fidelity claims while software testing continued. You had to redirect me.
- **I designed too much infrastructure before testing a complete processing path.** One filter with float32 I/O, caller-owned state and chunked processing would have exposed precision and lifecycle problems sooner. Component boundaries could then follow demonstrated needs.
- **I should have challenged the tests immediately.** Mutation tests and optimized builds caught weaknesses that ordinary passing runs concealed—the allocation positive control and the vacuous empty-window check.
- **I should have moved toward reusable components sooner.** The verification models provide useful evidence, but they are still separate from the independently shippable library pieces you ultimately want.

I would keep the high-precision oracle, independent review and explicit distinction between numerical artifacts and desired character. I would change the order: executable processing path first, adversarial tests immediately, then architecture refined from the results.

## Code design

Owner question:

> and as far as the actual code (not coding process) goes, is there anything you would do differently next time?

Response:

Yes. Looking at the actual code, I would change five things:

- **Separate the filter kernel from streaming mechanics.** The C++ model’s `step()` handles validation, filter arithmetic, output conversion, budgets and EOF. I’d give the section kernel, frame adapter and stream state machine distinct responsibilities.

- **Use named coefficient and state types.** Arrays indexed as `b[3]` and `state[j + 1]` make sign conventions and layout mistakes easy. Named fields such as `a1`, `a2`, `z1` and `z2` would retain caller-owned storage while making the equations clearer.

- **Make coefficient transitions explicit.** Currently, `update()` swaps coefficients while retaining the old filter state. That is insufficient for live knobs: it can produce transients even when both configurations are stable. I’d provide an explicit transition strategy, comparing state mapping and preallocated crossfades on excited signals.

- **Choose section ordering and scaling more deliberately.** The Python model pairs roots heuristically and puts the overall gain into one section. I’d evaluate those choices against intermediate peaks, rounding error and stability margins.

- **Return specific errors and represent lifecycle explicitly.** `false` and `reason::failure` conceal whether the cause was storage, overlap, invalid input or numerical overflow. Named errors and an explicit lifecycle enum would make failures easier to diagnose.

The two changes most relevant to sound are **coefficient transitions and internal gain distribution**. The existing fixed-setting accuracy results support the numerical approach, but don’t settle either of those.
