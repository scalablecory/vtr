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

## 2026-12-12 addition: Contour bass dynamics and API review

- Document type: self-review addition
- Date: 2026-12-12
- Author: Codex, the agent that performed the work
- Owning plan: [smartvektor-patents](smartvektor-patents.md)
- Reviewed revision: `2ecc433e`

The owner requested this further retrospective be recorded beside the plan.
The four questions and responses below are preserved verbatim. They cover the
implemented Contour bass dynamics, code organization, and API review before
implementation. These recommendations remain observations, not newly authorized
implementation work, accepted architecture decisions, or independent review.

### Code and DSP design

Owner question:

> now that this is implemented more fully? is there anything in it you wish you did better?

Response:

Yes. The biggest improvement would be **giving punch preservation its own response timing**.

Currently, onset relief shares the normal gain-recovery smoother. That means settings that smoothly control sustained boom can also delay relief when another kick arrives. I would separate those responses, then test closely spaced attacks. Causal processing still cannot preserve the beginning of an attack before detecting it.

Other things I would improve:

- **Support smooth control changes explicitly.** Configuration is currently immutable while bound; rebinding resets history and can click. I would distinguish ordinary knob changes from structural changes such as frequency, channel grouping, or sample rate, with caller-backed transitions where needed.
- **Separate detection from audio processing more clearly.** The dynamic band currently bundles filtering, linked detection, onset estimation, and gain application. A separate detector/control component would make independent sidechain tuning and multiple dynamic bands easier to compose.
- **Move more constant work into preparation.** Compression constants and group normalization could be prepared once. The current implementation repeats some validation and arithmetic each frame. I would measure before choosing optimizations.
- **Make the sound-quality tests broader.** Streaming and failure behavior have stronger coverage than musical behavior. I would add regressions for repeated kicks over sustained bass, changing levels, asymmetric stereo material, and transitions into silence. The stationary artifact measurements are useful, but limited.

The main remaining uncertainty is whether its behavior delivers the texture and punch you want. The software checks establish correctness under tested conditions; they haven’t established that preference.

### Code organization

Owner question:

> and what about code-wise, anything that you would organize differently?

Response:

Yes. I would keep the independently shippable component boundaries, but improve organization inside them:

- **Split `audio-dynamics/band.hpp` by responsibility.** It currently holds configuration, preparation, storage sizing, binding, detection, gain control, and processing. I’d separate preparation, control evaluation, and the stateful processor, retaining a convenient public umbrella header.
- **Group workspace arguments into a typed view.** Binding takes several similar spans. A `workspace_view` with named fields would make ownership clearer and reduce argument-order mistakes while preserving caller-owned allocation.
- **Separate channel geometry from evolving state.** Group membership counts currently live beside envelope and gain histories. An immutable link layout would clarify what reset clears and what remains fixed.
- **Consolidate overlap checking.** Audio processing and dynamics duplicate the byte-range overlap helper. That belongs in a shared, tested memory utility.
- **Preserve structured errors through composition.** The Contour adapter reduces detailed dynamics failures to `stage_failure`, and the WAV wrapper maps binding failures to `storage`. I’d retain component, cause, channel, and group information through the application boundary.
- **Keep WAV orchestration thinner.** Parsing settings, preparing the processing composition, and handling file I/O should have clearer internal boundaries as more effects are added.

My first changes would be the typed workspace and structured errors: both improve everyday use without changing the sound.

### Development approach: establish the API before implementation

Owner question:

> can you think of anything that would have helped you organize it better from the beginning?

Response:

Yes—a **small composition contract and a realistic caller example before implementation** would have helped most.

I decomposed the DSP into reusable primitives, but left too much of the surrounding API to emerge during implementation. I should also have defined:

- **What each object represents:** user settings, validated coefficients, immutable channel layout, evolving state, and temporary scratch.
- **Who owns each object:** its lifetime, whether it may change while bound, and what reset clears.
- **How failures travel:** one concrete example carrying a detailed DSP fault through a filter composition into the WAV application.
- **How controls change:** which updates preserve history, require a transition, or require rebuilding the composition.

Then I should have written a caller example that connects **two stages**, queries their storage, supplies buffers, advances windows, and handles failure. Even a design exercise with two dynamic bands would have exposed awkward workspace arguments, error propagation, and assumptions specific to one stage.

A useful addition to this repo would be a short **component-contract template** covering those questions, alongside the existing library checklist. The current checklist is strong on shipping and verification; this would help establish the shape of a component before its implementation grows.

### Clarification: API review

Owner observation:

> it sounds like you are describing API review

Response:

Yes. More specifically, **API review before implementation**, using realistic caller examples.

It should cover ownership, storage, lifecycle, composition, configuration changes, and errors—not just function signatures. For this work, reviewing a two-stage streaming example would likely have exposed several organizational problems early.

The component-contract document would support that review; the important step is exercising and challenging the proposed API before building around it.
