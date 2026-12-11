# session forensics — spec (sessioncat, sessionweb, fleet-push, store doors)

Status: shipped and browser-witnessed (SF-1..SF-4 closed 2026-12-06; page requirements pass on
the live corpus). Gap register: [conformance_matrix.md §D](conformance_matrix.md).

## What it is
The ability to go back through previous agent sessions and recover instructions, messages, tool
calls and files — the operator's words: "easily recover your instructions, when you forget
them". Two corpora, never conflated: the raw DSH session store (`.zstd` files, browsed by
sessionweb) and the store-side side table (pushed deltas, read by memoryd's doors).

## Corpus law
Nothing hard-codes a corpus root: `sessioncat` and `sessionweb` take it as an argument. On an
edit box it is the DSH session directory; on the fleet it is the ingest output inside the store.
The synthetic suite fixtures are a TEST corpus, never the browse target.

## Surfaces (measured 2026-12-10/11)
- **sessioncat** (`src/tools/sessioncat.hpp`+`.cpp`, exit law 0/1/2): `index`, `inventory`,
  `extract` (→quarantine with provenance sidecar), `stitch` (numbered read-result blocks
  reassembled; gaps, overlaps-with-disagreement, or conflicts REFUSE output — never patched),
  `recover` (operator law 2026-12-11: the last-known-state rebuild on ONE event-time timeline,
  sort (time, seq, provenance) — `write`/`edit` tool calls as INTENT (arguments decoded) plus
  numbered reads as DISK TRUTH; a write replaces, an edit patches (ambiguous old_string is a
  REPORTED miss, never a picked winner), a later read overwrites its lines; every path matching
  the needle joins one lineage — recovered files' project renamed (api-server → imagegen →
  open-local-services, measured), and renames are evolution; gaps materialize with line numbers
  PRESERVED (empty line, never a silent shift) and the CLI refuses them unless --allow-gaps).
  SHA-256 FIPS vectors, base64, image-magic sniffing pinned by `test_sessioncat.cpp`; recover
  law pinned by `test_sessioncat_recover.cpp` — suite total 20 cases (9 + 11) (measured 2026-12-11 via line-start FLEET_CASE census).
  First witness 2026-12-11: the OLS-era `ImageService.cpp` — 4,145 lines, zero gaps, from
  3 writes + 1,401 edits (1,082 applied, 319 missed across renames) + 2,099 numbered reads
  across the 485-session MSI corpus; sha256 4530d15c…7a3fca, held at `~/recovered/ols-source/`.
- **sessionweb** (`src/tools/sessionweb.cpp`, `make sessionweb`, 127.0.0.1): serves
  `web/sessions.html` with five doors — GET `/api/sessions` (FULL list from a size+mtime-keyed
  index cache; previews, per-session user-message and tool-call counts), GET detail (parsed
  conversation: user/assistant messages — reasoning excluded, tool calls with decoded file_path,
  result previews, files+tree; path outside the corpus root → refusal), GET inventory (metadata
  only), POST extract (ARM→CONFIRM), POST stitch (refusal on gaps). Forensic law: payload bytes
  reach disk only via extract→quarantine; caps are named constants and truncation is FLAGGED per
  row. The page renders the six operator requirements: every session, chat previews, tool-call
  table, user-message table, file table, file tree — browser-witnessed on the live corpus.
- **memoryd side table + five doors** (SF-2): the drain applies `session_delta` to
  `store_root/sessions/` (append-only `index.jsonl` + sha12 blobs); list, search, detail, files,
  export at the named 8 MiB cap truncated only at chunk boundaries. Law detail:
  [memory_spec.md](memory_spec.md); 22 suite cases (`test_memd_sessions.cpp`).
- **fleet-push** (`src/servers/session_push.cpp`): walks the session directory, chunks REAL TEXT
  ≤ 16384 B UTF-8-safe, POSTs the `/api/ingest` envelope with the bearer (endpoint arg; default
  names the live memoryd — a machine address kept out of code paths by the `--endpoint` dial),
  kill switch, and self-healing on `endpoint-absent` (404 before memoryd learned the door).

## Status and gaps
Done: everything above, witnessed (163- and 210-session live walks; re-stitch byte-identical to
a live source file at its sha).
Open defect: the push wire is plain HTTP (D-6) — the law is encrypted end-to-end before bulk
production use; until then SF stays local-to-corpus and the push carries no payload widening.
See matrix §D.

Studio navigation (doc-batch unit B, 2026-12-11): the studio top bar no longer links this
page. The page belongs to the sessionweb tool's origin: run the tool with a corpus root and
it serves `web/sessions.html` itself on the fleet box's loopback at port 9333
(`sessionweb.cpp:26-29`). The board host registers none of the five sessions doors — the
webhygiene pin reads them from `sessionweb.cpp`, not from fleet-control
(`test_webhygiene.cpp:231-237`) — so a same-origin link from the board's pages could only
land on a page that throws the transport's 404 in its own words (`sessions.html:659-662`).
The file stays in `web/` because sessionweb serves that same static directory; its exposure
on the board host fails honestly. Matrix §D records the same.
