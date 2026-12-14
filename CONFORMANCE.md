# CONFORMANCE — fleet-cpp vs SPEC.md

State document. One row per reviewed surface: what SPEC demands, what the tree
does, and the provenance of that claim. A row is **measured** only when a
command or read produced it *at this commit*; anything carried from an earlier
commit is labeled `carried` and is not a green light. The instrument is
`make speccheck` (src/tools/speccheck.cpp): it reports facts, never a verdict.

Provenance rule: `measured <commit>` / `carried <commit>` / `open`.

## footprint (instrument, measured at e38fdaf)

`speccheck SPEC.md` → files declared **62**, surface rows **68**, endpoint rows
**16**; **missing = 0**; **undeclared = 180**.

- missing 0: the one phantom (`web/board.js`, declared by the table but absent
  from disk and named by SPEC's own board-lifecycle law as an orphan no page
  loaded) was removed from the `## files` table at e38fdaf.
- undeclared 180: every `src/core/*`, `src/gitcore/*`, `src/tests/*`, several
  `src/servers/*.{hpp,cpp}`, `src/tools/*.{hpp,cpp}`, `src/tts/wav.hpp`,
  `web/ps-editor.js`, `web/vendor/codemirror-6.0.2.esm.js`. Whether tests and
  portability shims are *public surface* is an **operator ruling** (see Open
  decisions); until it lands the table under-declares by 180 and the number is
  reported, not hidden.

## subsystem conformance

| surface | SPEC demands | tree state | provenance |
|---|---|---|---|
| board / control | board pages + doors behind the token gate | complete | carried (suite gate tier 1, prior round) |
| project studio doors | local GitLab-class forge, one person | complete | carried |
| project studio git wire | clone/fetch/push over the git wire | complete | carried |
| image studio doors | 29-row census (16 doors + 13 aliases) | complete | carried |
| image engine seam | opt-in engine, ABI handshake | complete | carried |
| voice studio doors | audio.cpp engines | complete | carried |
| tts seam | voice synthesis | complete | carried |
| sessions forensics | every session, chats, files, trees | complete | carried |
| sessionweb host | read-only forensics host, 127.0.0.1:9333 | complete | measured: `ss` on NUC shows sessionweb bound 127.0.0.1:9333 |
| sessioncat | .zstd scan/stitch | complete | carried |
| memory store | git-backed store | complete | carried |
| mcp memory surface | memory_write/read/… | complete | carried |
| fleet-push ingest | session pusher | complete | carried |
| memoryctl cli | claim init/lint/fold/commit | complete | carried |
| fleet-probe | Linux-only telemetry probe | complete | carried |
| zstdcat | .zstd to stdout | complete | carried |
| safetensors2gguf | header-wholeness reader | complete | carried |
| gitcore library | blame/bundle/diff/fetch/merge/packfile/… | complete | carried |
| web baseline conformance | additive on measured baseline | complete | carried |
| boot-units | systemd-shaped units | complete | carried |
| release doors | build-rel.bat / build-rel.sh | complete | measured e38fdaf: build-rel.bat ran on X1 to a Release archive stamped 7f7d3f7; build-rel.sh ran on NUC to 87a8a97 (carried) |
| runner | vendored-engine runner | **partial** | open: its Makefile link names /home/yonneh/llama.cpp, purged; vendored-engine migration is queued work |
| suite gate tier 1 | full suite green | **partial** | open: not all suites green at every commit; device/libssh2-gated cases skip by design |
| suite gate tier 2 | suite + live doors green | **partial** | open: same gating as tier 1 |

## open gaps (the PLAN queue, position = order)

1. observe the standing switches end-to-end on a box that has a device — the
   engine Vulkan lane (SD_VULKAN) builds the sd tree's ggml-vulkan backend into
   the engine; the device observation runs once the NUC build lands.
2. the page-link case does not model how a link is actually resolved — the
   webhygiene page-link law must learn the current nav model (relative hrefs,
   FLEET_NAV_ONLY, absolute sessions target), not the retired origin-join.
3. a door that links on the box the fleet actually builds on — the Makefile's
   Windows link set (advapi32/ws2_32) so `make control` links on X1.
4. the `## files` table does not declare the tree — door wired (make speccheck);
   the 180-undeclared scope ruling is the open half (operator).
5. an agent cannot discover the surface it is told to use — add
   `GET /api/project/doors` so an agent can enumerate without reading source.
6. settings-fields is missing three named items (issue-label vocabulary, repo
   size stats, a gc door).
7. the studio page pretends to highlight, and its deep link is half-built —
   vendored hljs or the call deleted and the absence named; URL state must
   carry the open file.
8. the remotes tab has no auth probe and no https credential store — ls-remote
   probe door + OLS_GIT_CRED rows; the ssh half waits on R-15.
9. strike or fund R-15 (transport privacy) — five standing promises rest on no
   code; operator decision (vendoring a TLS lib / OpenSSH pipe is a real cost).

## open decisions (operator, never funded by a lane)

- **scope of the `## files` table**: are `src/tests/**` and `src/core/compat/**`
  public surface? The answer moves the undeclared count from 180 toward ~93 or
  back to 180. Reported, not assumed.
- **R-15**: strike the five transport-privacy promises or fund the vendoring.
- **studio highlight**: vendor highlight.js (new third-party file) or delete the
  silent-guard call and name the absence.