# 1. Research: what makes a code base workable for agents, and why agent-written code bases degrade

This chapter is the outside evidence the rest of the review is judged against. It was
gathered by a research agent on 2026-12-13 from the web; it does not describe this
repository. [The README](README.md#scorecard) applies its rubric (section 5) to vtr.

How far to trust it: every source below was fetched and read in that session unless
marked *not re-fetched*, *abstract only* or *unverified*. Numbers are quoted as the
fetched source gave them. The lead session did not re-fetch the sources, so treat a
figure as "reported by the source as read by an agent" and open the link before
quoting it elsewhere. One oddity is recorded as found: the Cursor rules page [S22] was
served from another domain under another product name. Source keys in brackets refer to
the list in section 6.

Evidence labels: **E** = empirical study, **V** = vendor guidance, **P** = practitioner report, **R** = reasoning or classic principle.

## 1. Summary of the evidence

- The strongest empirical results are negative ones. Generated repository overviews do not help agents find files and cost about 20% more [S1]. Agent code gets worse with each iteration and prompting does not change the slope [S7]. Most models regress existing behaviour during long maintenance [S8]. Wrong documentation hurts comprehension while missing documentation mostly does not [S12].
- Vendor guidance from Anthropic, OpenAI, Cursor, Amp and GitHub converges on the same shape. Keep a short always-loaded file, load scoped rules on demand, put procedures in skills, and move hard rules to deterministic enforcement [S15-S25].
- The practitioner reports from teams with very large agent-written code bases agree with each other. They describe a map-style instruction file, a versioned in-repository knowledge base checked by CI, architecture enforced by custom lints whose messages instruct the agent, and continuous clean-up by background agents [S26-S31].
- Several popular claims have thin or mixed support: ideal file size, whether more comments help, and whether context files improve task success at all. Section 4 covers these.

## 2. Principles

### A. Instruction and context architecture

**P1. Always-loaded context holds only what the agent cannot derive from the code.**
- Mechanism: every always-loaded line takes attention on every task. Instruction adherence falls as instruction count rises.
- Evidence: **V** and **E**.
  - Claude Code docs: "target under 200 lines per CLAUDE.md file. Longer files consume more context and reduce adherence" [S15]. Best practices: the file "works best when it only holds what Claude couldn't work out from the code itself", and if a line is ignored "the file has grown long enough that the line gets lost" [S16].
  - IFScale (Jaroslawicz et al., July 2025): the best models keep "near-perfect performance through 150 or more instructions before declining", and the best reaches 68% at 500 instructions. The task is keyword inclusion only, so transfer to coding rules is an inference [S10].
  - Gloaguen et al. recommend limiting human-written files to instructions not already in the README [S1].

**P2. The root instruction file is a map, and the manual lives elsewhere (progressive disclosure).**
- Mechanism: a small stable entry point leaves room for the task. Detail is fetched just in time.
- Evidence: **V** and **P**.
  - OpenAI's harness-engineering post (Feb 2026): one large AGENTS.md failed for four reasons: it crowds out the task, "when everything is marked important, nothing is", it rots, and it cannot be checked mechanically. They replaced it with a file of about 100 lines used as a table of contents into a structured `docs/` tree [S26].
  - Anthropic's context-engineering post (Sep 2025): aim for "the smallest possible set of high-signal tokens", with just-in-time retrieval [S17].
  - Skill guidance: body under 500 lines, references "one level deep", and a table of contents in reference files over 100 lines, because agents may preview files partially [S19].
  - HumanLayer (Nov 2025): root file under sixty lines, and "prefer pointers to copies" [S30].

**P3. Scope instructions to the directory or file pattern they govern, loaded on demand.**
- Mechanism: a rule for one subsystem costs nothing in sessions that never touch it.
- Evidence: **V** only.
  - Claude Code loads subdirectory CLAUDE.md files when a file there is read, and offers `paths:`-scoped rules. `@` imports "don't reduce context cost" [S15].
  - Codex concatenates AGENTS.md root to leaf and stops at `project_doc_max_bytes`, 32 KiB by default [S21].
  - Amp loads subtree files only when the agent reads a file in that subtree [S23]. Cursor has glob-attached rules and says "keep rules under 500 lines" [S22]. Copilot has `applyTo` path instructions [S24].
  - agents.md reports the OpenAI main repository had 88 AGENTS.md files [S20].
  - No empirical study of nested files was found. The one efficiency study excluded repositories with more than a root file [S2].

**P4. A rule that must always hold is enforced by the harness, not written as prose.**
- Mechanism: prose is advisory and the model decides whether it applies. A hook, lint or CI step is deterministic.
- Evidence: **V** and **P**.
  - Anthropic: "If something has to happen every time, make it a hook, a deny rule, or a managed setting." Adding emphasis that still fails means "the line belongs in a hook". The docs also say to "keep the enforced set small" [S16].
  - Cursor: "Don't copy full style guides; use a linter instead" [S22]. HumanLayer: do not use an LLM as a linter [S30].
  - Böckeler (Apr 2026): "computational" sensors (tests, linters, type checks) are cheap and reliable, while "inferential" ones are probabilistic [S29].

**P5. Procedures live in on-demand skills, written concisely and tested.**
- Mechanism: only the name and description are always loaded.
- Evidence: **V**. Anthropic's skill guide says "only add context Claude doesn't already have", use consistent terminology, avoid time-sensitive content, and "create evaluations BEFORE writing extensive documentation" [S19].

**P6. Instruction files are hand-curated and non-redundant. Do not generate overviews.**
- Mechanism: generated files restate what the agent would find anyway and add steps.
- Evidence: **E**, contested (see 4.1).
  - Gloaguen et al.: LLM-generated context files changed resolution by -0.5% on SWE-bench Lite and -2% on their second benchmark (neither significant), raised steps by 2.45 and 3.92, and raised cost by about 20% and 23%. Developer-written files gave +2.4% (not significant) at up to 19% more cost. Overviews did not reduce the steps before the agent first touched a relevant file. With all other documentation removed, generated files helped by 2.7% [S1].
  - HumanLayer advises against `/init` [S30]. Anthropic says after `/init` "the work is mostly removing lines" [S16].

### B. Verification and feedback

**P7. One fast, quiet, documented way to build, test and lint, with output shaped for an agent.**
- Mechanism: read operations and tool output dominate agent token use. Noisy output displaces the task.
- Evidence: **E**, **V** and **P**.
  - Carlini (Anthropic, Feb 2026): print a few lines, log detail to files, put `ERROR` and the reason on one line for grep, pre-compute summaries, and offer a `--fast` deterministic subsample because the agent cannot tell time [S27].
  - Anthropic on tools (Sep 2025): paginate and truncate (Claude Code caps tool responses at 25,000 tokens by default) and write actionable errors "rather than opaque error codes or tracebacks" [S18].
  - SWE-agent (2024): interface design "affects agents' behavior and performance" [S5]. Its ablation details (lint-on-edit, 100-line viewer) come from search summaries only: *unverified against the paper*.
  - SWE-Pruner (Jan 2026): 23-54% token reduction on agent tasks with improved success rates [S6]. The "read operations are 76.1% of tokens" figure appeared only in a search snippet: *unverified*.
  - Ronacher (June 2025): tools must be fast, and hangs are worse than crashes [S31]. Factory (Jan 2026): "A codebase with poor feedback loops will defeat any agent you throw at it" [S28].

**P8. Tests are the specification, and CI blocks regressions.**
- Mechanism: an agent optimises whatever verifier it is given. Without a regression gate, new work breaks old work.
- Evidence: **E** and **P**.
  - Carlini: the verifier "must be nearly perfect". New features "often broke existing functionality" until CI enforcement was added [S27].
  - SWE-CI (Mar 2026; 100 tasks, 68 repositories, 20 models): most models have a zero-regression rate below 0.25, and only the two Claude Opus models exceeded 0.5 [S8].
  - Anthropic's long-running harness post (Nov 2025): agents marked features complete without end-to-end testing. A feature list where agents may only flip `passes` fixed this [S25].

**P9. Lint and check messages tell the agent how to fix the problem.**
- Evidence: **P** and **V**. OpenAI: "Because the lints are custom, we write the error messages to inject remediation instructions into agent context" [S26]. Böckeler: sensors are most powerful when their messages are written for LLM consumption [S29].

**P10. Architecture is enforced mechanically (dependency direction, layers, boundaries).**
- Mechanism: an agent pattern-matches on nearby code. An executable rule stops a violation before it becomes a pattern to copy.
- Evidence: **P** and **R**. OpenAI enforces fixed layers with structural tests and custom lints, which "allow speed without decay or architectural drift" [S26]. Böckeler: clear module boundaries and strong typing make a code base more "harnessable" [S29]. C++ Core Guidelines P.5, "Prefer compile-time checking to run-time checking" [S36].

### C. Code properties

**P11. Names are descriptive, unique and greppable.**
- Mechanism: agents navigate by text search, and names carry much of the intent.
- Evidence: **E** and **P**.
  - Le et al. (Oct 2025): obfuscating identifiers cut class-level summarisation accuracy by 11.0 to 28.6 points (GPT-4o 87.3 to 58.7). Misleading names cut execution prediction by up to 8.9 points [S11].
  - Ronacher: "Prefer functions with clear, descriptive and longer than usual function names over classes" [S31]. Anthropic: avoid vague names such as `helper`, `utils` [S19].

**P12. Locality: a unit is understandable from a small portion of the source.**
- Mechanism: each extra file needed for a change costs reads and risks a miss.
- Evidence: **R** and **P**. Gross (2020): "The behaviour of a unit of code should be as obvious as possible by looking only at that unit of code" [S33]. Ronacher: "Keep important checks local", and "avoid inheritance and overly clever hacks" [S31].

**P13. Deep modules with small, explicit, strongly typed interfaces.**
- Mechanism: a signature-level summary is enough to use the module, so the agent need not read the implementation.
- Evidence: **E** (indirect) and **R**.
  - Aider's repo map sends the "most often referenced" identifiers and signatures in a default 1k-token budget, on the premise that signatures suffice to use an API [S32].
  - CrossCodeEval (2023): completions improve clearly when cross-file context is supplied [S13].
  - Ousterhout, *A Philosophy of Software Design* (2018), on deep modules: *not re-fetched*. Core Guidelines I.1 "Make interfaces explicit", I.4 "Make interfaces precisely and strongly typed", I.5 "State preconditions (if any)" [S36].

**P14. One canonical way per task, and shared utilities over hand-rolled helpers.**
- Mechanism: an agent copies what it sees. Two patterns make the choice arbitrary, and each session adds a third.
- Evidence: **P** and **V**. OpenAI's "golden principles" include preferring shared utility packages over hand-rolled helpers [S26]. Cursor: "Point to canonical examples rather than duplicating code" [S22]. Anthropic: flag "an old pattern that's everywhere but that new code must not copy" [S16]. Claude Code docs: contradicting instructions mean "Claude may pick one arbitrarily" [S15].

**P15. Healthier code (low complexity, few smells) is broken less often by AI edits.**
- Evidence: **E**, limited. Borg et al. (Jan 2026; 5,000 Python files of 60-120 SLOC): break rates were lower for healthy code in every model (for example Qwen 19.3% against 27.8%). The gap was not significant for Sonnet 4.5 (13.2% against 16.0%) or Claude Code (3.8% against 5.2%). Tree AUC was only 0.544-0.565, and several authors work for the metric's vendor [S9].

**P16. Boring, stable, explicit technology.**
- Evidence: **P**. OpenAI: "boring" technology is easier for agents to model [S26]. Ronacher prefers explicit context passing and plain SQL, and notes "Agents struggle with Python's magic" [S31].

### D. Knowledge, state and maintenance

**P17. What the agent cannot see in the repository does not exist.**
- Evidence: **P**. OpenAI: "anything it can't access in-context while running effectively doesn't exist" [S26].

**P18. A wrong document or comment is worse than none, so documentation needs mechanical freshness checks.**
- Mechanism: agents treat prose as trusted context.
- Evidence: **E** and **P**.
  - Macke and Doyle (2024): "incorrect" documentation "can greatly hinder code understanding", while "incomplete or missing documentation does not seem to significantly affect" it [S12].
  - OpenAI runs CI jobs that check the knowledge base is current and cross-linked, plus a recurring doc-gardening agent [S26]. Cursor: reference files instead of copying, which "prevents them from going stale" [S22].

**P19. A short architecture map states invariants, including absences.**
- Evidence: **R** and **P**. matklad (2021): a codemap answering "where's the thing that does X?", names not links, invariants expressed as an absence of something, and "only things that are unlikely to frequently change" [S34]. OpenAI keeps ARCHITECTURE.md beside AGENTS.md [S26]. Caveat: the generated overviews in [S1] did not speed up file discovery.

**P20. Cross-session state is explicit, structured and split into active and completed.**
- Evidence: **V** and **P**. Anthropic: progress file, feature list, git log and a fixed "getting up to speed" routine [S25]. Carlini: READMEs and progress files for agents that start with no context [S27]. OpenAI: `exec-plans/active/`, `completed/` and a tech-debt tracker [S26].

**P21. Clean-up is continuous, automated and done by a fresh context.**
- Evidence: **P** and **V**. OpenAI spent "every Friday (20% of the week)" cleaning "AI slop", which did not scale. Background agents now open small refactoring PRs, and debt is "like a high-interest loan" [S26]. Carlini used dedicated agents for deduplication, design critique and documentation [S27]. Cursor still needs "periodic fresh starts to combat drift and tunnel vision" [S27b]. Anthropic: a fresh reviewer helps "because it hasn't seen your reasoning" [S16].

**P22. Agent cost is measured, and instruction files are evaluated like code.**
- Evidence: **E** and **V**. Gloaguen et al.: rigorously evaluate any context file before adopting it [S1]. Lulla et al. measured wall-clock time and tokens with and without AGENTS.md [S2]. Anthropic: `/usage` breaks usage down by skill and subagent, and `/doctor prompt-audit` finds stale or contradictory instructions [S15, S16]. Factory's readiness report runs in CI [S28].

## 3. Degradation modes, with evidence

1. **Iterative erosion that prompting does not stop.** SlopCodeBench (Mar 2026; 36 problems, 196 checkpoints, 15 agents): erosion rises in 77% of trajectories and verbosity in 75.5%. Agent code is 2.3x more verbose and 2.0x more eroded than 473 open-source Python repositories. Quality prompts cut initial erosion by up to 62.3% but "do not slow iterative degradation", and they raise cost by about 12.1% [S7].
2. **Duplication instead of reuse.** GitClear 2025 (211 million changed lines): copy/pasted lines rose from 8.3% (2021) to 12.3% (2024), and moved lines fell from 25% to under 10% [S3]. GitClear 2026 (623 million changes): duplicated blocks rose from 40.3 to 73.0 per million changed lines, and moved code fell to 3.8% [S4]. Both are vendor research about AI-assisted authorship in general, not agents. The Cursor difference-in-differences study found duplicate line density up 7.03%, not significant [S14].
3. **Complexity and warnings rise, then velocity falls.** He et al. (MSR '26; 806 adopting and 1,380 control repositories): static-analysis warnings +30.26% and complexity +41.64%. Velocity gains were significant only in the first two months [S14]. The paper's text also cites about 25% for complexity, a discrepancy it does not explain.
4. **Regressions during maintenance.** SWE-CI: more than 75% of samples saw at least one regression for most models. All 20 models scored below the human code on maintainability index, while 15 beat it on Pylint score [S8].
5. **Debt that persists.** Liu et al. (2026; 302,579 AI-authored commits, 6,299 repositories): 89.3% of introduced issues are code smells, and 22.7% of tracked issues survive at HEAD [S8b].
6. **Instruction-file accretion.** Chatlatanagulchai et al. (Nov 2025; 2,303 files): files grow by small additions and deletions are negligible. Median Flesch Reading Ease for CLAUDE.md files is 16.6 [S2b]. OpenAI lists rot as a failure of the monolithic file [S26].
7. **Defensive code and narration.** Practitioner posts describe try/catch that hides failures, re-checked invariants and comments narrating changes. The evidence is weak and opinion-level, apart from GitClear's "error-masking constructs rose 47%" [S4]. These posts were seen only as search results and were not read.
8. **Overconfident completion claims.** Borg et al.: Claude Code summaries claimed "zero functionality changes" while sometimes breaking behaviour [S9]. Anthropic reports agents declaring the job done early [S25].
9. **Test bloat, plan and document sprawl, convention drift between sessions.** No empirical study was found. The OpenAI and Anthropic posts treat plan lifecycle as a design concern but give no measurements of sprawl.

## 4. Contested or unproven

**4.1 Do context files help?**
- Against: Gloaguen et al. found no significant success gain and about 20% more cost, and overviews did not speed up localisation [S1].
- For: Lulla et al. (Jan 2026; 10 repositories, 124 PRs, Codex only) found a 28.64% lower median wall-clock time and 16.58% fewer median output tokens with AGENTS.md. Correctness was not evaluated, and median total tokens rose 1.29% [S2].
- Reading: the studies measure different things on small tasks. Neither tested a 320,000-line repository, nested files or non-Python code. What is supported: minimal, human-written, non-redundant, tooling-focused content. Reported inconsistencies: [S1] gives a 7% developer-versus-LLM margin in its introduction and 2.4% elsewhere, and its second benchmark was named AGENTbench in a search summary and CTXbench in the version fetched.

**4.2 Do more comments help?** Vitale et al. (Jan 2026) report bug-fix accuracy "up to threefold" higher with comments, but for models trained with them [S12b]. Macke and Doyle found missing documentation mostly harmless and wrong documentation harmful [S12]. No study was found that measures stale comments inside an agent's working repository. The defensible position is few, accurate comments that state intent.

**4.3 Ideal file and function size.** No controlled study of agent edit accuracy against file length was found. Chong et al. (Apr 2026) report LLMs struggle with "contexts (function or file) outside a certain size range" without giving the range in the abstract [S9b]. Borg et al. found SLOC had little predictive value, within 60-120 SLOC only [S9]. OpenAI lints file size but gives no threshold [S26]. "Small files" is practitioner convention, not a measured result.

**4.4 Does long context still matter?** Chroma (July 2025; 18 models): performance "varies significantly as input length changes, even on simple tasks", and a single distractor reduces it [S10b]. "Lost in the Middle" (2023) found position effects [S10c]. Anthropic's current docs say running out is rare with 1M-token windows, while a focused context "gets you better answers and costs less" [S16]. Chroma also found coherent haystacks did worse than shuffled ones, so "well-organised" context is not automatically easier to use.

**4.5 Instruction-count ceilings.** HumanLayer's "~150-200 instructions" [S30] comes from IFScale, whose task is keyword inclusion [S10]. It is a heuristic, not a limit for coding rules.

**4.6 Productivity.** METR's randomised trial (July 2025; 16 developers, 246 tasks, early-2025 tools) found a 19% increase in completion time in mature repositories [S14b]. It predates current agents.

**4.7 Long-term coherence.** OpenAI says it does not yet know how architectural coherence evolves over years in a fully agent-generated system [S26].

**Not found:** studies of llms.txt, of "codemap" files as such, of doc tests or link checkers for agent success, or of test-suite bloat.

## 5. Rubric for reviewing a repository (yes/no or measurable)

Instruction architecture
1. Is the root instruction file under 200 lines [S15]? Record the line and instruction counts.
2. Could each line be derived from the code or a linter? Count the lines that could.
3. Does the root file point to deeper documents instead of containing them?
4. Are subsystem rules in nested or path-scoped files that load on demand?
5. Do any two instruction sources contradict each other? Count the cases.
6. Does every path, command and tool named in instructions and skills exist? Count dead references.
7. Is each exception-free rule backed by a hook, lint or CI check? List the prose-only ones.
8. Is the enforced set small enough to maintain [S16]?
9. Are skills under 500 lines with references one level deep [S19]?
10. Was any always-loaded content generated wholesale without curation?

Verification
11. Is there one documented command each for build, single test and lint?
12. Does a passing check print under a screen of output, with failures on one greppable line?
13. Does a component's inner loop finish in minutes? Measure it.
14. Do custom lint and check messages say how to fix the problem?
15. Does CI block regressions in existing tests on every merge?
16. Are dependency direction and layering checked by a tool?

Code
17. For a sample of 20 public symbols, does a grep for the name return one definition and no unrelated hits?
18. How many files are named `util`, `helper`, `common` or `misc`, and how many near-duplicate helpers does a clone detector find?
19. What is the duplicated-block density, and its trend across commits?
20. What is the file-size and function-size distribution, and how many outliers are there?
21. Can a module be used from its header and README alone? Sample five.
22. Is there one canonical example per recurring task (new component, new test, new driver)?

Documentation and state
23. In a sample of 20 README or comment claims, how many are false against the code?
24. Do comments narrate history ("previously", "now", "fixed") instead of stating intent? Count by grep.
25. Is there a short architecture map that states invariants and absences?
26. Are plans split into active and completed, and can a fresh session find the current state in under five reads?
27. Is there a mechanical freshness check (link checker, generated index, doc test) in CI?
28. Is there a recurring clean-up pass with recorded results?

Measurement
29. Is agent cost (tokens, time, steps to first relevant file) recorded for representative tasks?
30. Has any instruction file or skill been A/B tested with and without, as [S1] and [S19] recommend?

## 6. Sources

Empirical
- [S1] Gloaguen, Mündler-Sasahara, Müller, Raychev, Vechev (ETH Zurich, LogicStar.ai). "Evaluating AGENTS.md: Are Repository-Level Context Files Helpful for Coding Agents?" arXiv:2602.11988 (Feb 2026; v3 stamped 29 Sep 2026). https://arxiv.org/html/2602.11988
- [S2] Lulla et al. "On the Impact of AGENTS.md Files on the Efficiency of AI Coding Agents." arXiv:2601.20404 (Jan 2026; v2 30 Mar 2026). https://arxiv.org/html/2601.20404
- [S2b] Chatlatanagulchai et al. "Agent READMEs: An Empirical Study of Context Files for Agentic Coding." arXiv:2511.12884 (17 Nov 2025). https://arxiv.org/html/2511.12884v1
- [S3] GitClear. "AI Copilot Code Quality: 2025 Look Back at 12 Months of Data" (2025; page undated). https://www.gitclear.com/ai_assistant_code_quality_2025_research
- [S4] GitClear. "The Maintainability Gap: AI Code Quality in 2026" (2026; page undated). http://www.gitclear.com/the_ai_code_quality_maintainability_gap
- [S5] Yang et al. "SWE-agent: Agent-Computer Interfaces Enable Automated Software Engineering." arXiv:2405.15793 (May 2024). https://arxiv.org/abs/2405.15793
- [S6] Wang et al. "SWE-Pruner: Self-Adaptive Context Pruning for Coding Agents." arXiv:2601.16746 (23 Jan 2026). https://arxiv.org/abs/2601.16746
- [S7] Orlanski et al. "SlopCodeBench: Benchmarking How Coding Agents Degrade Over Long-Horizon Iterative Tasks." arXiv:2603.24755 (Mar 2026; v2 7 May 2026). https://arxiv.org/html/2603.24755
- [S8] Chen et al. "SWE-CI: Evaluating Agent Capabilities in Maintaining Codebases via Continuous Integration." arXiv:2603.03823 (Mar 2026; v4 1 Apr 2026). https://arxiv.org/html/2603.03823
- [S8b] Liu et al. "Debt Behind the AI Boom: A Large-Scale Empirical Study of AI-Generated Code in the Wild." arXiv:2603.28592 (Mar 2026). https://arxiv.org/html/2603.28592
- [S9] Borg, Hagatulah, Tornhill, Söderberg. "Code for Machines, Not Just Humans: Quantifying AI-Friendliness with Code Health Metrics." arXiv:2601.02200 (5 Jan 2026). https://arxiv.org/html/2601.02200v1
- [S9b] Chong et al. "Can LLMs be Effective Code Contributors? A Study on Open-source Projects." arXiv:2604.23340 (25 Apr 2026; abstract only). https://arxiv.org/abs/2604.23340
- [S10] Jaroslawicz et al. (Distyl AI). "How Many Instructions Can LLMs Follow at Once?" arXiv:2507.11538 (15 July 2025). https://arxiv.org/html/2507.11538v1
- [S10b] Hong, Troynikov, Huber (Chroma). "Context Rot: How Increasing Input Tokens Impacts LLM Performance" (14 July 2025). https://www.trychroma.com/research/context-rot
- [S10c] Liu et al. "Lost in the Middle: How Language Models Use Long Contexts." arXiv:2307.03172 (July 2023). https://arxiv.org/abs/2307.03172
- [S11] Le et al. "When Names Disappear: Revealing What LLMs Actually Understand About Code." arXiv:2510.03178 (3 Oct 2025). https://arxiv.org/html/2510.03178v1
- [S12] Macke, Doyle. "Testing the Effect of Code Documentation on Large Language Model Code Understanding." arXiv:2404.03114 (3 Apr 2024; abstract only). https://arxiv.org/abs/2404.03114
- [S12b] Vitale et al. "On the Impact of Code Comments for Automated Bug-Fixing: An Empirical Study." arXiv:2601.23059 (30 Jan 2026; abstract only). https://arxiv.org/abs/2601.23059
- [S13] Ding et al. "CrossCodeEval: A Diverse and Multilingual Benchmark for Cross-File Code Completion." arXiv:2310.11248 (Oct 2023). https://arxiv.org/abs/2310.11248
- [S14] He, Miller, Agarwal, Kästner, Vasilescu (CMU). "Speed at the Cost of Quality: How Cursor AI Increases Short-Term Velocity and Long-Term Complexity in Open-Source Projects." MSR '26, arXiv:2511.04427. https://arxiv.org/html/2511.04427v3
- [S14b] Becker, Rush, Barnes, Rein (METR). "Measuring the Impact of Early-2025 AI on Experienced Open-Source Developer Productivity." arXiv:2507.09089 (July 2025). https://arxiv.org/abs/2507.09089

Vendor guidance
- [S15] Anthropic. "How Claude remembers your project" (Claude Code docs, fetched 2026-12-13). https://code.claude.com/docs/en/memory
- [S16] Anthropic. "Best practices for Claude Code" (fetched 2026-12-13). https://code.claude.com/docs/en/best-practices
- [S17] Anthropic. "Effective context engineering for AI agents" (29 Sep 2025). https://www.anthropic.com/engineering/effective-context-engineering-for-ai-agents
- [S18] Anthropic. "Writing effective tools for agents" (11 Sep 2025). https://www.anthropic.com/engineering/writing-tools-for-agents
- [S19] Anthropic. "Skill authoring best practices" (fetched 2026-12-13). https://platform.claude.com/docs/en/agents-and-tools/agent-skills/best-practices
- [S20] AGENTS.md (Agentic AI Foundation, Linux Foundation). https://agents.md/
- [S21] OpenAI. Codex AGENTS.md guide (fetched 2026-12-13; redirected from developers.openai.com). https://learn.chatgpt.com/docs/agent-configuration/agents-md
- [S22] Cursor rules documentation (fetched 2026-12-13; cursor.com redirected to this page, which calls the product Grok Build). https://docs.grok.com/build/agents-window/rules
- [S23] Amp. "AGENTS.md" manual page. https://ampcode.com/docs/customize/agents-md
- [S24] GitHub. "Best practices for using Copilot to work on tasks." https://docs.github.com/en/copilot/tutorials/coding-agent/get-the-best-results
- [S25] Anthropic. "Effective harnesses for long-running agents" (26 Nov 2025). https://www.anthropic.com/engineering/effective-harnesses-for-long-running-agents
- Google Jules docs (AGENTS.md in the repository root; no size or nesting guidance found). https://jules.google/docs/

Practitioner reports
- [S26] Ryan Lopopolo (OpenAI). "Harness engineering: leveraging Codex in an agent-first world" (11 Feb 2026). https://openai.com/index/harness-engineering/
- [S27] Nicholas Carlini (Anthropic). "Building a C compiler with a team of parallel Claudes" (5 Feb 2026). https://www.anthropic.com/engineering/building-c-compiler
- [S27b] Wilson Lin (Cursor). "Scaling long-running autonomous coding" (14 Jan 2026). https://cursor.com/blog/scaling-agents
- [S28] Factory. "Agent Readiness" (20 Jan 2026). https://factory.com/news/agent-readiness
- [S29] Birgitta Böckeler (Thoughtworks). "Harness engineering for coding agent users" (2 Apr 2026). https://www.martinfowler.com/articles/harness-engineering.html
- [S30] Kyle (HumanLayer). "Writing a good CLAUDE.md" (25 Nov 2025). https://www.humanlayer.dev/blog/writing-a-good-claude-md
- [S31] Armin Ronacher. "Agentic Coding Recommendations" (12 June 2025). https://lucumr.pocoo.org/2025/6/12/agentic-coding/
- [S32] Aider. "Repository map." https://aider.chat/docs/repomap.html

Classic principles
- [S33] Carson Gross. "Locality of Behaviour (LoB)" (29 May 2020). https://htmx.org/essays/locality-of-behaviour/
- [S34] Alex Kladov (matklad). "ARCHITECTURE.md" (6 Feb 2021). https://matklad.github.io/2021/02/06/ARCHITECTURE.md.html
- [S36] C++ Core Guidelines (rules I.1, I.4, I.5, P.1, P.3, P.5 verified; the NL comment rules were not reached in the fetch). https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines
- *Not re-fetched, cited from prior knowledge:* John Ousterhout, *A Philosophy of Software Design* (2018), deep modules and information hiding; Michael Nygard, "Documenting Architecture Decisions" (2011); Ford, Parsons, Kua, *Building Evolutionary Architectures* (2017), fitness functions; Google C++ Style Guide and LLVM Coding Standards on comments.

### Which classic principles matter more for an agent than for a human

- **Locality and greppability** matter more. A human builds a durable mental map; an agent rebuilds it each session by search and pays tokens for every file read.
- **Accuracy of prose** matters more. A human discounts a stale comment using memory of the project's history; an agent has none and treats prose as current [S12].
- **Executable constraints over conventions** matter more. A human absorbs a convention once; an agent must be re-told each session or stopped by a tool [S16, S26].
- **Consistency** matters more, because the agent generalises from whatever it reads nearby [S26].
- **Decision records** matter at least as much, because otherwise the reason for a constraint exists nowhere the agent can read [S26].
- **Deep modules** matter more when the interface is all the agent needs to load [S32].
