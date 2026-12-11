# Specs extraction — provenance (2026-12-10, lead)

Road: session forensics only. The specs/ home had been lost from C:\Projects\memory\; the
DSH session corpus (`C:\Users\Yonneh\.dsh\sessions`, 223 session files measured this round)
carries the numbered read-result blocks, and `sessioncat stitch` reassembles them.

Tool: build/probe/sessioncat-r105.exe, compiled fresh from HEAD 5b7b051 this session
(r105_scat.o + r105_json.o + the z_*.c.o zstd set). Session tooling verified alongside:
tsessioncat-r105 9/9, tmemsess 22/22, tsession_push 18/18, all exit 0, run from repo root.

## Extracted files (C:\Projects\memory\specs\)
1. project_studio_spec.md — 44,619 B. Stitch report: chunks=90, numbers=622, max_number=622,
   gap_numbers=[], conflicts=[]. sha256 c41d3ab9b98cd1eb1d7ea44e98210b17bfc3ea3b589adf7bdb59e431141a5470 —
   EXACTLY the authority hash PLAN §4 records (C41D3AB9…5470). Byte size matches the PLAN
   record too. This is the same document, recovered again, byte-identical.
2. image_studio_spec.md — 36,889 B. Stitch report: chunks=7, numbers=591, max_number=591,
   gap_numbers=[], conflicts=[]. sha256 f019139bb5e04696e75ac771f5c10bd3367704ccb43b4cff529ec0e4d0e87d79.
   Size and line count match the PLAN record (591 L / 36,889 B); the PLAN carries no hash for
   this one, so the value above becomes the reference hash from today.
3. audio_studio_spec.md — RECONSTRUCTED, not stitched. No read-result block for any
   voice_studio_spec path exists in the corpus (probed: stitch --path audio/voice/ocr needles
   → status empty). It is built from the tree's shipped voice studio (voicesvc.hpp/cpp door
   table, data root, seam law — every citation line-numbered there) plus the OLS recovery
   audit preserved inside session 9419e04f (withheld-file catalogue: webui/voice.js 141,232 B,
   webui/tts.js 56,068 B, voice.html, voice_studio_spec.md; the audit states the full 331-file
   tree incl. the withheld audio set survives on the NUC at ~/ols-final/tree-clean/).
   The path is gone: ~/ols-final was re-measured absent on the NUC 2026-12-11 (lead-measured),
   so retrieval closes as unreachable. The reconstruction stands as fleet's spec of record unless
   the operator produces a surviving copy.

## Round 2 (same day): two more docs recovered into the specs home
4. lane_contract.md — 8,753 B, **125/125 lines**, chunks=5, gap_numbers=[], conflicts=[],
   sha256 cced0f9f0cb5d1d3 (full: cced0f9f0cb5d1d3f2ca10d067b078e5021b…). PLAN §4 carried this
   as PARTIAL (one chunk recovered, "until SF completes it"): the corpus now covers lines 1..125
   with zero gaps — the PARTIAL status is superseded by this measurement.
5. SPECS-PROVENANCE.md — 1,850 B, 18/18 lines, chunks=3, gap_numbers=[], conflicts=[],
   sha256 626b9287798e89a776bca2c4a1cb8d00210b275…
Not recoverable by stitch (no read blocks anywhere in the corpus): sf4/AUDIT.md, sf4/conformance-matrix.md,
sf4/project_studio_plan.md (the RECONSTRUCTED one died with memory\sf4\; it was written, never read back,
so the corpus holds no numbered read of it — its content is gone unless an OLS-era/NUC road resurfaces it).

## Reproduction
  sessioncat-r105 index  <root> --out …                       # 223 sessions
  sessioncat-r105 stitch <root> --path project_studio_spec.md --out … --report …
  sessioncat-r105 stitch <root> --path image_studio_spec.md  --out … --report …
Stitch law: gaps, overlaps-with-disagreement, or conflicts refuse the output; both files above
came back with gap_numbers=[] and conflicts=[].

## 2026-12-11: home is this tree
An operator correction retired a planted law: the sentence that specs must stay out of the repo
(memory repo, never mirrored into the public tree) NEVER EXISTED as an operator instruction — it
was a hallucination written into plan prose and into AGENTS.md, and it is corrected wherever it
was slopped. The standing instruction was always: maintain the specs in the tree, committed.
The six documents now live in specs/ here; the memory lanes that held them
(C:\Projects\memory\specs, sf4, fleet-cpp-work, _archive, plan-history) were retired by operator
order the same day. Git history is the versioned home from here on.

## Corpus facts measured this round
- 223 .zstd session files under 4 project roots (--C-Projects-- 179, --C-Projects-memory-- 31,
  --D-Projects-AI-hasWeather-- 12, mcp-control 1); 1,081.6 MB decompressed total.
- The full-text scan found no audio/voice/OCR studio spec reads; the one audio_studio hit is a
  prior agent's reasoning wondering whether the file exists — recorded as non-evidence.
