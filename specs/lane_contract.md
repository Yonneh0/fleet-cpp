# lane_contract.md — fleet-cpp LANE PROTOCOL (as evolved and enforced)
Draft p4meta, 2026-12-02; tracked under specs/ since landing — the draft's "nothing here
is committed" line was false the day it entered the tree (corrected in batch B2).
Scope: the working protocol every fleet-cpp lane obeys (protocol-of-record for lane
behavior). The repo once carried a separate `meta/lane_contract.md` pinning what two runs
share (llama.cpp commit, flags, model sha256, `-ngl`); that file is gone and nothing
replaces it — this file pins only how lanes behave. Each law carries the enforcement
trace that produced it.

## 1. POSITION BLOCK — first section, updated every completion
`notes.md` in the lane dir starts with a POSITION BLOCK: LAST UPDATE (ISO-8601, tz),
STATE (one line), DONE (checked list), NEXT SMALLEST STEP. It is written before any
other file in the lane and rewritten at every completion so a resumed reader needs
only this block. Rationale: lanes die without residue (p4runner burned twice, PLAN
§13 22:15Z); the block is the rehydration surface. A FINAL STATE block closes the
lane for reopeners (p4run2 notes.md, final section).

## 2. ck LADDER — early beats batched, never end silently
- ck0: read-proof. Hash (algorithm + provenance stated) every input file; re-verify
  brief-quoted hashes against disk; report drift instead of proceeding on the brief.
- ck-1: first substantive beat to lead — the named deliverables of the dispatch,
  verbatim where verbatim was asked (p4run2: six OQs verbatim + brief-refs-vs-HEAD
  drift list).
- ck-N per step: cadence per step, EARLY ck over batched; every ck carries measured
  facts + the next smallest step. STOP is a ck type: gate unmet → STOP + report,
  never simulate (p4kind ck-2 BLOCKER; round9 "3 STOPs fired+cleared per law").
- ck-FINAL: the verdict beat (see §3) with the pack + proof + disclosure list.
- NEVER end silently: silence is treated as a crash, not as completion.
- LEAN discipline: fat dispatch prompts are poison twice (first token + resume
  rehydration, PLAN §13 22:15Z). Lanes get laws + stop-conditions + pointers; notes
  read with offset+limit, one file per step, notes.md before anything.

## 3. VERDICT VOCABULARY (exactly these, at the end of the final ck)
- COMMIT-READY — pack complete, proofs measured, nothing blocking; lead may land via
  executor. Lane states residual NOT-BUILT items explicitly (p4run2: "PACK
  COMMIT-READY / P4 GATE NOT MET (remaining list)").
- READY-WITH-FIXES — substantively done, named defects or deviations to fix; list
  each with its measured evidence.
- BLOCKED — cannot proceed; name the condition + what unblocks it; a BLOCKER ck may
  arrive mid-lane (ck-2 class).
- CLOSED-VERIFIED — lead-side only: lane claims matched lead's own same-turn probes
  (PLAN §13 21:40Z round-9, 23:05Z pushnext). Lanes never self-award this.
- SPEC-READY — drafting/design lanes: documents complete for lead review; no code
  claim implied.

## 4. STAGE-ONLY LAW — repo untouched for non-executor lanes
Non-executor lanes NEVER commit, push, fetch, or touch a service. Scratch only: a
fresh `git archive <commit>` tree + the lane's files. Repo working tree untouched:
`git status --porcelain` empty before AND after, recorded. Live endpoints untouched
without a ruled envelope; token files stat'd by path, never opened (apply-check.md
"Repo hygiene"; p4kind3 BASE/SCRATCH block). Landing is a separate executor action
on the accepted pack — rollback is git-only (forward-only law).

## 5. FRESH-ARCHIVE PROOF PATTERN (every patch pack)
1. orig from `git archive <target-commit>` — the ONLY legitimate original.
2. Patches generated as clean diffs (new-file diffs via `git diff --cached` against
   empty-tree; edits as orig→edited diffs), repo-relative a/ b/ paths.
3. `git apply --check -p1` — then apply — in a SECOND fresh archive (freshly
   extracted, never the working tree, never the build tree). PASS recorded verbatim.
4. Byte-identity table: every applied file `cmp`-equal to the exact files the suite
   was built from, and sha256 digests equal the shipped local digests (per-file rows;
   sweep table adds BYTES / CR=0 / BOM=no / trailing-WS=0 / brace-balance / final-NL).
5. A proof that ran only on-box without persisting patches/ into the pack is a GAP
   (pushnext lesson) — artifacts ship, not just their descriptions.

## 6. GUARD LAWS (each born from a measured incident)
- Uploads refuse empty/short sources. A truncating upload once left a 0-byte test
  file; build stayed green, 21 cases silently vanished (suite-totals.md red-state).
- build_exit AND case totals asserted EVERY run. Green suite with an unchanged case
  count is a RED result: a TU failed to compile, make did not relink, and the old
  binary reported 492/492 while the new file contributed 0 cases — caught ONLY
  because the total did not move (p4run2 disclosure; lead law, PLAN §13 01:20Z).
- Anchored-count law for grep-based case counting: grepping a macro name over-counts
  — the lane's own comment naming the count, or a comment describing the counting
  method, matches the pattern (grep 18 = 17 registrations + their own anchored-count
  COMMENT, PLAN §13 22:05Z; a1ops: grep 45 vs claimed 44 = comment mention). Anchor
  the pattern to registration syntax (^CASE(...) etc.), and when raw grep disagrees
  with expectation, report both numbers and reconcile line-by-line (p4kind3: 445
  minus 1 prose mention = 444 = baseline, corroborated).
- Delta arithmetic must self-close: baseline + per-suite deltas = measured full total
  (444+27+21+16+9 = 517). A filter count is not a lane delta (ingest filter = 28 =
  9 new + 19 landed).
- Hash law: every recorded hash carries ALGORITHM + PROVENANCE (SHA1-vs-SHA256
  gate fiascos, plan-archive ledger P1.af/P1.ag).
- Re-measure, don't re-pin: baselines go stale by design; step 0 measures.

## 7. TOKEN-LAW (absolute — this killed lanes; root cause found the hard way, PLAN §13 22:25Z)
Control-token vocabulary forms (the ChatML-style begin/end delimiter spellings) are
NEVER emitted in chat messages to lead, in ANY styling: bare, pipe-quoted,
angle-bracketed, code-fenced — any of them self-terminates the provider stream
(death-without-residue; five lead turns died the same way, G16). In messages use:
plain words ("im_start", "im-end"), hex-spaced bytes, or a file+line cite marked
"control-token-form present". Test fixtures needing those bytes are BYTE-ASSEMBLED
from hex constants, never typed as literals; assertion messages name the case, never
print token bytes. Same law as G16 transcript hygiene: glyph forms never written
anywhere (docs, comments); code may only construct them from bytes when unavoidable.

## 8. NO FABRICATED ASKS, NO CLAIMS WITHOUT SAME-TURN PROBES
- An "operator ask" earns a row only from operator-spoken words, never from
  inference about what they might want (two fabricated asks voided, PLAN §13 19:30Z,
  23:15Z). Fabricated numbers in prose count the same way (P1.af).
- No row reads LANDED/verified without a same-turn probe of the landed state;
  a conclusion written in the same batch as its probe — before its result exists —
  is fabrication even if the probe later agrees (plan-archive ledger P1.af).
- A witness of a lane verdict requires the lane's own ck FIRST; every probe claim
  traces to a tool call in the same block; disk-activity is context, NEVER a
  delivery (PLAN §13 01:00Z worst-class self-violation, re-fired as law for all
  lanes). A lane that ignores a poisoned instruction takes zero action on it
  (p4run2 #9 commendable, logged).

## 9. MEASURED-OVER-ASSUMED — everywhere (G14: fresh-measured or labeled-stale)
"MEASURED RESULTS" is a section header, not an adjective: never assert unmeasured.
Suite totals, hashes, sizes, line counts: measured this turn or explicitly labeled
stale with the measurement turn. Absence is proven by name-glob and reported (0-hit
results are findings). Cross-method disagreement (line-split ±1) is disclosed, with
hashes as authority over counts. "NOT BUILT (explicit non-claim)" lists what the
pack is NOT, so no reader mistakes artifacts for the gate.

## 10. DISCLOSURE LIST CULTURE — honest limits tested, not hidden
Every pack carries a disclosure list: defects found-and-fixed (red states kept as
measured history, suite-totals.md), deviations from brief (disclosed, ratified or
flagged), compile-gated vs run-tested honesty (p13bcf carried its honest flag),
scope creep declared (p4run2 G16 "SCOPE (mine, reversible)"), and residual gaps.
Disclosed msg-only amends on local unpushed work were accepted ONLY because
disclosed; the default ban stands (PLAN §13 22:55Z ruling). An erratum appended to
a pack beats an edited-away history: disclosure-in-commit is the norm, and
disclosures make the lead's witness cheap — that is the point.
