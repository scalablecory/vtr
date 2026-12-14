# Self-review: phase 12e groundwork (transactional-store research)

## 1. Header
- **Date:** 2026-12-13.
- **Task:** research for phase 12e, with no builds:
  - item 15's survey of the SQLite, LMDB and littlefs test suites and of the crash-consistency papers;
  - the evidence for the embedding index and its datasets;
  - prior art and pitfalls of optimistic validation;
  - the design's risks, ranked.

  Deliverable: research/txstore-12e.md and a row in research/README.md.
- **Plan item:** `plan/phase-12e-transactional-store.md` items 10, 11, 14 and 15. This was groundwork only, so nothing was ticked.
- **Branch:** `worktree-agent-a3fae15f61cde93e9`, commit `db505057`. The lead's message gave no merge commit hash.
- **Lead's merge notes:** the research/README.md row conflicted with the 13g research row; the lead kept both. The lead folded findings 1–8 into 12e:
  - decisions 18, 15, 1 and 17;
  - a new decision 31;
  - item 10's additions;
  - three new "Settled by measurement" entries.

## 2. Process
- **Order of work:**
  1. The phase file, FORMAT.md, research/README.md, then the exfat README's Verification section.
  2. Web sources, in the order the brief listed the topics: SQLite, littlefs, the papers, the vector papers, the OCC sources.
  3. Two local checks once the survey needed them: the `memory_device` fault API, then decision 0051.
  4. The document, written in one pass. Then a citation fix, the checks and the commit.
- **What I would change:**
  - Read `memory_device.hpp` and decision 0051 *before* the web survey, not partway through. Knowing that the device already models SQLite's crash VFS (keep/lose/tear/reorder) would have aimed the survey at what the device lacks from the start. That gap is the explicit-outcome power cut and the flush-failure semantics, which became findings 7 and 8.
  - I reached both findings late, by luck, and they were among the most actionable.
- **When I checked:** I checked the cited section numbers for the Abyss paper only after writing the document. pdftotext had interleaved its two columns, and my first citation (§5.6) was wrong; I fixed it to §5.2. Checking the section headings when extracting the quote would have avoided the edit.

## 3. Inefficiency
- **WebFetch on PDFs:**
  - Four fetches of PDFs (ALICE, Silo, Abyss, and the usenix redirect) came back unreadable. The fetch's model sees only binary.
  - Recovering each took one more call: copy the saved file into the scratchpad, run `pdftotext`, then grep.
  - Fetching the PDF with the intent to run pdftotext from the start would have saved about four calls.
- **Partial pages:** about six fetches answered only part of the question. Abstract pages lack section details; the RaBitQ HTML is 240 KB and needed a second fetch at an offset. One question per fetch, aimed at the section, would have been cheaper.
- **Refused fetches:**
  - Stanford's GloVe page (connection refused) and SQLite's sqllogictest (a bot check) cost a call each and produced leads, not facts.
  - ACM's DOI page returned 403.
  - Author-hosted PDFs were the route that worked.
- **No waiting:** there were no builds and no background jobs, so no time went to waiting.

## 4. Rework
- **The Abyss section number** (§5.6 to §5.2). The cause was a tool that misled me: pdftotext's column interleaving put the theta-sensitivity text right after the §5.1 heading.
- **The README row conflict.** The cause was the shared index table. research/README.md is not sorted, so two workers adding rows near the end conflict. The lead resolved it. I had placed my row "before register.md" without a sort rule to follow.
- **docs_check: three backticked paths from other projects** (littlefs's tests/test_exhaustion.toml, twice, and LMDB's libraries/liblmdb/Makefile).
  - My report said "0 problems", but that run came before `git add`. docs_check apparently scans only tracked files, so the new, untracked document was never checked.
  - The paths look like repo paths because `tests/` and `libraries/` are top-level directories here.
  - I found them only when I ran the check again for this self-review. I fixed them in the self-review's commit.
  - The cause is a tool that misled me, and an order I had not checked: run docs_check after `git add`. If main holds the merged copy, docs_check there fails the same way until this commit is merged.
- **Nothing in the findings was reworked by the lead.** All eight design findings were adopted.

## 5. The work product
- **Shape:** the document is long, about 330 lines. Its two densest parts are the right ones to keep:
  - section 1.5's technique table, which is item 15's checklist draft;
  - section 5's findings.
- **What I would change:**
  - Split section 1.5's table out as the "checklist beside the README" that item 15 names, so that it moves with the component when txstore lands. That belongs to the 12e worker, not to now.
- **Evidence quality:** three findings rest on reading primary sources rather than abstracts, and they are the strongest:
  - the Hadamard padding: the rotator's source and RaBitQ §3.1.2;
  - Silo's phantom handling: §4.6, read in full;
  - ALICE's garbage in the log: §4.4.2.

  The weakest are the dataset licenses: four are leads. Item 14 must verify them before it fetches any data.
- **What is missing:**
  - a 384-dimension dataset with a clear license;
  - SD-card numbers (A1/A2 IOPS).

  Both are flagged as open, not filled in.

## 6. Scripts and tools
- **Proposal: `tools/research/pdf_text.py URL-or-saved-path --grep REGEX [--section N]`.** It would take a WebFetch-saved PDF (or download one into a fresh scratch directory), extract its text with pdftotext, and print the matching lines with their nearest section heading. It would have saved:
  - the three manual copy, pdftotext and grep runs;
  - the wrong section number, by printing the heading beside each match.
- **WebFetch** does not say up front that a PDF is unreadable through it. Its first answer for ALICE asked me to paste the text. A note in research/FORMAT.md would help: fetch PDFs for their saved file, never for an answer.
- **`docs_check.py`** reported "0 problems" on a new file that was not yet `git add`ed, which hid three bad paths (section 4). It should check untracked Markdown files too, or say how many files it scanned.

## 7. Instructions
- **The brief:**
  - "Proposed new paths are plain text (docs_check)" was clear, and I followed it.
  - The brief said "a row in research/README.md's table" without a placement rule. `.claude/rules/plan.md` says hand-kept index tables are "sorted, so that two workers' additions merge cleanly", but research/README.md's table is not sorted. So the rule could not be followed, and the conflict happened.
- **research/FORMAT.md:**
  - It asks for "the version, commit or revision of each source". For web pages and GitHub master branches I recorded "master (commit not recorded)". That is honest, but weak.
  - The format could say what to record for a living web page: its own "last updated" date, or the fetch date.
- **vtr-worker.md:** the report section's "For a text-only item…" paragraph fit this task well.

## 8. Recommendations
- [rule] Sort research/README.md's table alphabetically by path, as `.claude/rules/plan.md` requires of hand-kept indexes. Concurrent research rows would then stop conflicting.
- [script] Add `tools/research/pdf_text.py` as in section 6.
- [script] `docs_check.py`: include untracked Markdown files, or print the count of files scanned. Until then, [agent] vtr-worker.md should say to run it after `git add`.
- [rule] research/FORMAT.md: for a web page or a moving branch, record the page's own "last updated" date or the fetch date. Fetch PDFs for their saved file, never for an answer.
- [prompt] A research brief that touches a vtr component should name the local headers and decisions to read *first* (here `memory_device.hpp` and decision 0051), so that the survey targets the gaps.
- [prompt] Item 14's brief should say that the dataset licenses marked as leads in research/txstore-12e.md section 6 must be verified before any data is fetched.
