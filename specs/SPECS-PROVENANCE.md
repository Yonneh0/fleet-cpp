# SPECS-PROVENANCE - recovered 2026-12-05 from DSH session transcripts (session forensics, rev.1 ad-hoc method; superseded by SF-1 per PLAN §5)
Method: transcripts (X1 ~/.dsh/sessions, staged decompressed on NUC ~/recovery/tx) walked as JSON;
read-tool results (<path> headers, NNN:-numbered content) had numbering stripped; numbered chunks stitched by line number;
gaps/overlaps checked; duplicate reads cross-compared; dedupe by sha. VERBATIM ONLY - recovered text is evidence of what was
written in past sessions, not truth (hallucination-era sessions exist). Verify rulings with the operator before enforcing.

project_studio_spec.md  SHA256=C41D3AB9B98CD1EB1D7EA44E98210B17BFC3EA3B589ADF7BDB59E431141A5470
  = read-result chunks: session 7cc91907-7ef2-4a3a-95a7-f88c585b6d9b line 285 (file lines 1-320) + line 290 (lines 321-622);
  gapless 1-622; cross-checked vs independent read in 9419e04f-7670-47a1-8568-e5bd69ee1183 line 167 (172-line overlap, 0 diffs).
image_studio_spec.md    SHA256=F019139BB5E04696E75AC771F5C10BD3367704CCB43B4CFF529EC0E4D0E87D79
  = single complete read: session 7cc91907 line 298 (lines 1-591, gapless).
lane_contract.md        SHA256=D224C2E5894EFC3956A31909AC163B7E2CDC973A8F29F8A60F400A3DDD79113E
  = PARTIAL: one read-result chunk (session session-0c23e99c line 9096); file lines 1-125 recovered, gaps above; total length unknown.
  Original was memory\p4meta\lane_contract.md, 'Draft p4meta 2026-12-02, LOCAL draft for lead review'.

NOT recovered (SF targets): shared-law spec.md; project_studio_plan.md.
Original home of specs: memory\p16arch\specs\ (pre-2026-12-04), moved to memory\_archive\2026-12-04-closed\p16arch\specs\ by operator
instruction, deleted in the 2026-12-04 cleanup (deletion was NOT operator-instructed). This docs repo is their versioned home.
