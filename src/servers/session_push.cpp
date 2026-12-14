// session_push.cpp — main() for the X1 session-push successor (fleet binary
// replacing the PS V0 push-sessions.ps1). ALL laws live in session_push_svc
// (single decision table) — this file is the run choreography only:
// discover (READ-ONLY walk, never junctions) -> decode (vendored zstd) ->
// chunk REAL TEXT <= 16384B UTF-8-safe -> POST /api/ingest envelope
// {kind:session_delta, actor:x1-session-push, payload:{text,session,sha}}
// -> advance ONLY on accepted-or-dedup-skip -> atomic state write (temp+move,
// V0 schema verbatim so V0 offsets survive handover either direction).
// Offline/refused = ONE quiet line, exit 0 (OPERATOR-RULED); 401 = the ONLY
// loud class, exit 1. Caps: 8MiB text per file, 64MiB per run — the rest is
// carried to the next tick (the queue IS the unadvanced offsets).
// No getenv anywhere: config = argv + compiled-in X1 defaults (scan law).
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/store.hpp" // sha256_hex: the object lane verifies before it ever sends
#include "session_wire.hpp" // the shared attachment/manifest law (the receiver compiles it too)
#include "session_push_svc.hpp"

namespace {

std::string stamp_now() {
  const std::time_t tt = std::time(nullptr);
  std::tm tmv{};
#ifdef _WIN32
  localtime_s(&tmv, &tt);
#else
  localtime_r(&tt, &tmv);
#endif
  const int y = tmv.tm_year + 1900, mo = tmv.tm_mon + 1, d = tmv.tm_mday;
  const int hh = tmv.tm_hour, mi = tmv.tm_min, se = tmv.tm_sec;
  auto pad2 = [](int v) { return (v < 10 ? "0" : "") + std::to_string(v); };
  return std::to_string(y) + "-" + pad2(mo) + "-" + pad2(d) + " " + pad2(hh) + ":" + pad2(mi) +
         ":" + pad2(se);
}

// V0 self-rotating log law: keep last 300 lines when > 256 KiB.
void rotate_if_big(const std::string& path) {
  std::error_code ec;
  auto sz = std::filesystem::file_size(path, ec);
  if (ec || sz <= 262144ull)
    return;
  std::ifstream in(path, std::ios::binary);
  std::vector<std::string> lines;
  std::string line;
  while (std::getline(in, line))
    lines.push_back(std::move(line));
  in.close();
  if (lines.size() > 300)
    lines.erase(lines.begin(), lines.end() - 300);
  std::ofstream out(path + ".rot", std::ios::binary);
  for (const auto& l : lines)
    out << l << "\n";
  out.close();
  std::filesystem::rename(path + ".rot", path, ec);
  if (ec)
    std::fprintf(stderr, "pusher: log rotate failed: %s\n", ec.message().c_str());
}

void log_line(const std::string& logfile, const std::string& msg) {
  rotate_if_big(logfile);
  std::ofstream out(logfile, std::ios::binary | std::ios::app);
  if (!out) {
    std::fprintf(stderr, "pusher: cannot open log: %s\n", logfile.c_str());
    return;
  }
  out << stamp_now() << "  " << msg << "\n";
}

} // namespace

int main(int argc, char** argv) {
  using namespace fleet::push;

  std::string endpoint =
      "http://10.255.0.9:9121/ingest"; // the door memoryd.cpp:619 registers; /api/ingest was never a door
  std::string tokenfile = "C:\\Users\\Yonneh\\.fleet\\memoryd.token";
  std::string statefile = "C:\\Users\\Yonneh\\.fleet\\push-state.json";
  std::string logfile = "C:\\Projects\\memory\\pushnext\\push-log.txt";
  // --root and --attachments-root APPEND (the deployment law: a config may add a tree
  // without restating the compiled-in ones). That law made a scoped run impossible:
  // pointing --root at one directory still walked every compiled-in tree.
  // --no-default-roots clears both default lists at the point it appears, so the roots
  // named after it are the whole job. Defaults are unchanged when the flag is absent —
  // the deployment behaviour nobody asked to alter.
  std::vector<std::string> roots{"C:\\Users\\Yonneh\\.dsh\\sessions"};
  // [ATT 2026-12-13] The attachment store the session files reference. Without this
  // second root the pusher shipped 517-object-worth of references and none of the
  // bytes — which is the defect this lane exists to close.
  std::vector<std::string> att_roots{
      "C:\\Users\\Yonneh\\.dsh\\attachments\\v1\\objects"};
  bool want_att = true;
  // Bounds the operator may trade for a specific run (each is logged at start): the
  // name law, the whole-decode bound, and the per-run text budget. The compiled
  // defaults below stay exactly as they are for every run that does not ask.
  bool loose_names = false;
  std::uint64_t max_comp = kMaxCompressedFile;
  std::uint64_t max_run = kMaxRunTextBytes;
  std::uint64_t max_decode = kMaxRunTextBytes; // whole-file DECODED bound
  std::string att_statefile; // "" => derived from --state below

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    auto need = [&](std::string& out) {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "pusher: missing value for %s\n", a.c_str());
        return false;
      }
      out = argv[++i];
      return true;
    };
    std::string v;
    if (a == "--endpoint") {
      if (!need(v))
        return 1;
      endpoint = v;
    } else if (a == "--token-file") {
      if (!need(v))
        return 1;
      tokenfile = v;
    } else if (a == "--state") {
      if (!need(v))
        return 1;
      statefile = v;
    } else if (a == "--log") {
      if (!need(v))
        return 1;
      logfile = v;
    } else if (a == "--root") {
      if (!need(v))
        return 1;
      roots.push_back(v);
    } else if (a == "--attachments-root") {
      if (!need(v))
        return 1;
      att_roots.push_back(v); // appends, the same rule --root follows
    } else if (a == "--att-state") {
      if (!need(v))
        return 1;
      att_statefile = v;
    } else if (a == "--no-attachments") {
      want_att = false; // text lane only (the pre-ATT behaviour, kept reachable)
    } else if (a == "--no-default-roots") {
      roots.clear();
      att_roots.clear();
    } else if (a == "--loose-names") {
      loose_names = true; // accept *.jsonl.zstd, not only session*.jsonl.zstd
    } else if (a == "--max-compressed-file" || a == "--max-run-bytes") {
      if (!need(v))
        return 1;
      const unsigned long long n = std::strtoull(v.c_str(), nullptr, 10);
      if (n == 0 || n > (1ull << 31)) {
        std::fprintf(stderr, "pusher: %s wants a byte count in 1..2147483648\n", a.c_str());
        return 1;
      }
      if (a == "--max-compressed-file")
        max_comp = n;
      else
        max_run = n;
    } else if (a == "--max-decode-bytes") {
      if (!need(v))
        return 1;
      const unsigned long long n = std::strtoull(v.c_str(), nullptr, 10);
      if (n == 0 || n > (2ull << 30)) {
        std::fprintf(stderr, "pusher: --max-decode-bytes wants a byte count in 1..2147483648\n");
        return 1;
      }
      max_decode = n;
    } else {
      std::fprintf(stderr, "pusher: unknown arg: %s\n", a.c_str());
      return 1;
    }
  }

  // Two of these bounds describe the SAME file from two ends: a file allowed past the
  // on-disk gate but refused by the decoder is refused forever, which is exactly the
  // silent starvation this pass exists to close. Refusing the combination at startup
  // turns that into one loud sentence instead of a tick after tick of skips.
  if (max_decode < max_comp) {
    std::fprintf(stderr,
                 "pusher: --max-decode-bytes (%llu) is below --max-compressed-file (%llu); a "
                 "transcript cannot decode to less than its compressed size, so every file in "
                 "that band would be refused every tick\n",
                 max_decode, max_comp);
    return 1;
  }

  // Every bound this run trades away is written to the log, so a log line explains
  // the run's shape instead of a later reader guessing which binary did what.
  if (loose_names || max_comp != kMaxCompressedFile || max_run != kMaxRunTextBytes ||
      max_decode != kMaxRunTextBytes) {
    log_line(logfile,
             "run law OVERRIDE names=" +
                 std::string(loose_names ? "*.jsonl.zstd" : "session*.jsonl.zstd") +
                 " max_compressed_file=" + std::to_string(max_comp) + " (default " +
                 std::to_string(kMaxCompressedFile) + ") max_run_bytes=" +
                 std::to_string(max_run) + " (default " + std::to_string(kMaxRunTextBytes) +
                 ") max_decode_bytes=" + std::to_string(max_decode) + " (default " +
                 std::to_string(kMaxRunTextBytes) + ")");
  }

  // token: FILE PATH only; bytes never printed, never in argv (V0 law).
  std::string token;
  {
    std::ifstream in(tokenfile, std::ios::binary);
    if (!in) {
      log_line(logfile, "token file missing/unreadable — cannot authenticate, offsets NOT "
                        "advanced, retry next tick");
      return 0;
    }
    std::getline(in, token);
    while (!token.empty() && (token.back() == '\r' || token.back() == '\n'))
      token.pop_back();
  }

  // state (corrupt => rebuild from scratch + warn; dedup absorbs the re-spool)
  std::string state_text;
  {
    std::ifstream in(statefile, std::ios::binary);
    if (in)
      state_text =
          std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  RunState st;
  bool corrupt = false;
  if (!state_load(state_text, st, corrupt)) { /* partial fill; rebuild below */
  }
  if (corrupt) {
    log_line(logfile, "warn: push-state.json corrupt/truncated — rebuilt from scratch "
                      "(conservative re-spool; sha-dedup absorbs duplicates)");
    st = RunState{};
  }
  if (st.files.empty() && !state_text.empty() && !corrupt)
    st.version = 1; // fresh file keeps schema
  if (st.version != 1)
    st.version = 1; // schema identity stays V0-compatible (handover law)
  std::map<std::string, FileRec> idx;
  for (const auto& r : st.files)
    idx[r.path] = r;

  // Run state declared before the lanes: post_lane below closes over these three
  // (they were declared further down before the attachment lane existed, and the
  // lane's decision table needs to stop the same tick the text lane stops).
  const long long now_s = static_cast<long long>(std::time(nullptr));
  bool stop_all = false;
  int exit_code = 0;
  std::string last_status = "ok";
  std::uint64_t run_used = 0;

  // [ATT] The attachment lane's own progress document. Kept separate from
  // push-state.json because that file's codec is V0-compatibility law; a lane with
  // new fields gets a new file, not a renegotiated schema. A corrupt one starts
  // fresh — losing attachment progress costs re-push only, since every chunk the
  // receiver has already filed dedupes on its own sha.
  if (att_statefile.empty())
    att_statefile = statefile + ".att.json";
  AttState att;
  bool att_corrupt = false;
  {
    std::ifstream in(att_statefile, std::ios::binary);
    std::string att_text;
    if (in)
      att_text =
          std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (!att_state_load(att_text, att, att_corrupt)) { /* partial fill; rebuilt below */
    }
  }
  if (att_corrupt) {
    log_line(logfile, "warn: attachment state corrupt/truncated — rebuilt from scratch "
                      "(every chunk already at the receiver dedupes on its own sha)");
    att = AttState{};
  }
  std::set<std::string> refs_seen(att.refs.begin(), att.refs.end());
  std::set<std::string> manifest_done(att.manifests.begin(), att.manifests.end());
  std::map<std::string, ObjRec> obj_idx;
  for (const auto& o : att.objects)
    obj_idx[o.hex] = o;

  // One decision table for the two new kinds. The text lane keeps its own verbatim
  // (it is V0-ported law with a line-per-class history); this one reproduces the
  // same stops — down/auth/queue-full/absent all end the tick, a rejection retries
  // next tick — without re-writing that block a third time.
  auto post_lane = [&](const std::string& body, const std::string& what, bool& ok_out) {
    ok_out = false;
    const PostResult pr = http_post(endpoint, token, body, kNetTimeoutS);
    if (pr.down) {
      std::string off = line_offline();
      if (pr.why)
        off += " (why=" + std::to_string(pr.why) + ")";
      log_line(logfile, off);
      last_status = "nuc-offline";
      stop_all = true;
      return;
    }
    const Reply r = classify(pr.status, pr.body);
    if (r == Reply::Accepted || r == Reply::DedupSkip) {
      ok_out = true;
      return;
    }
    if (r == Reply::AuthFault) {
      log_line(logfile, line_auth_fault());
      last_status = "auth-401";
      exit_code = run_exit_for(r);
      stop_all = true;
      return;
    }
    if (r == Reply::QueueFull) {
      log_line(logfile, "queue full at memoryd — " + what + " resumes next tick (natural backpressure)");
      last_status = "queue-full";
      stop_all = true;
      return;
    }
    if (r == Reply::EndpointAbsent) {
      log_line(logfile, "endpoint not live yet (HTTP 404) — " + what + " resumes next tick");
      last_status = "endpoint-absent";
      stop_all = true;
      return;
    }
    std::string btrim;
    for (char c : pr.body) {
      if (c == '\r' || c == '\n')
        c = ' ';
      btrim.push_back(c);
    }
    if (btrim.size() > 120)
      btrim = btrim.substr(0, 120) + "...";
    log_line(logfile, "server rejected " + what + " (HTTP " + std::to_string(pr.status) +
                          " body=" + btrim + ") — retried next tick");
    if (last_status == "ok")
      last_status = "server-rejected";
  };

  // discover (READ-ONLY walk; belt-guard notices logged verbatim)
  std::vector<std::string> nf;
  const auto files = walk_roots(roots, nf, 12, loose_names);
  for (const auto& s : nf)
    log_line(logfile, s);

  // What one session file owes the store beyond its text: the attachmentIds it
  // references (recorded every tick the file is read — a file whose text landed
  // last tick still owes its bytes this one), and once its text is fully pushed,
  // the declaration of what the file IS. A reference list wider than one line is
  // split into parts; it is never truncated.
  auto att_file_work = [&](const Walked& f, const std::string& text, bool complete) {
    if (!want_att)
      return;
    const std::vector<std::string> ids = fleet::wire::attachments_referenced(text);
    for (const std::string& h : ids)
      refs_seen.insert(h);
    if (!complete || stop_all)
      return;
    const std::string ssha = fleet::store::sha256_hex(text);
    const std::string key = f.rel + "\n" + ssha;
    if (manifest_done.count(key) != 0)
      return; // already declared on this exact stream
    const std::size_t per = fleet::wire::kMaxAttachmentsPerManifest;
    const std::size_t parts = ids.size() <= per ? 1 : (ids.size() + per - 1) / per;
    const std::size_t nchunks = count_chunks(text);
    bool all_ok = true;
    for (std::size_t p = 0; p < parts; ++p) {
      const std::size_t b = p * per;
      const std::size_t e = b + per < ids.size() ? b + per : ids.size();
      const std::vector<std::string> slice(ids.begin() + static_cast<std::ptrdiff_t>(b),
                                           ids.begin() + static_cast<std::ptrdiff_t>(e));
      bool ok = false;
      post_lane(fleet::wire::manifest_body(f.rel, text.size(), ssha, nchunks, slice, p, parts),
                "manifest for " + f.rel, ok);
      if (!ok) {
        all_ok = false;
        break;
      }
    }
    if (all_ok) {
      manifest_done.insert(key);
      log_line(logfile,
               "declared session " + f.rel + " (" + std::to_string(ids.size()) +
                   " attachment reference(s), " + std::to_string(parts) + " manifest part(s), stream " +
                   std::to_string(text.size()) + " bytes, sha " + ssha.substr(0, 12) + "…)");
    }
  };

  for (const auto& f : files) {
    if (stop_all)
      break;
    if (f.size_unknown) {
      // The bound below is announced in a log line, so it must be enforceable: an
      // unread size is not 0, and 0 would pass every bound this file states.
      // Offsets are NOT advanced - the file is retried, never quietly dropped.
      log_line(
          logfile,
          "skip file (size unreadable: whole-decode bound not applicable, NOT pushed this tick): " +
              f.key);
      continue;
    }
    if (f.size > max_comp) {
      log_line(logfile,
               "skip file (compressed size " + std::to_string(f.size) + " above whole-decode bound " +
                   std::to_string(max_comp) + ", NOT pushed this tick): " + f.key);
      continue;
    }
    if (!f.mtime.empty() && now_s - std::atoll(f.mtime.c_str()) < kFreshSec)
      continue; // mid-write guard: defer one tick, silently (V0 find -newermt)
    std::string raw;
    {
      std::ifstream in(f.key, std::ios::binary);
      if (!in) {
        log_line(logfile,
                 "skip file (unreadable/perm-denied; offsets NOT advanced, retry next tick): " +
                     f.key);
        continue;
      }
      raw = std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    std::string text, derr;
    if (!zstd_decode_all(raw, text, derr, max_decode)) {
      // The reason string (derr) is what memoryd/zstd actually reported — naming a
      // class here ("corrupt/foreign container") was a guess that is false for the
      // over-bound case (zstd_decode_all refuses at kMaxRunTextBytes, see the bound
      // law there), so the line carries the real reason and no invented class.
      log_line(logfile, "skip file (zstd decode refused: " + derr + ") — offsets NOT advanced");
      continue;
    }
    FileRec rec;
    auto it = idx.find(f.key);
    if (it != idx.end())
      rec = it->second;
    else {
      rec.path = f.key;
    }
    if (text.size() < rec.offset) {
      log_line(logfile, "rotated/truncated: offset reset to 0, re-spool from start (sha-dedup "
                        "absorbs overlap): " +
                            f.key);
      rec.offset = 0;
    }
    rec.size = text.size();
    rec.mtime = f.mtime;
    if (text.empty()) {
      log_line(logfile, "empty file: recorded (nothing to push): " + f.key);
      idx[f.key] = rec;
      att_file_work(f, text, true); // an empty stream is still a declared stream
      continue;
    }
    if (rec.offset >= text.size()) {
      idx[f.key] = rec;
      att_file_work(f, text, true); // text already in: the declaration and bytes still owed
      continue;
    } // fully pushed

    int chunks = 0;
    bool hit_run_cap = false;
    bool hit_file_cap = false;
    const std::size_t start_offset = rec.offset;
    while (rec.offset < std::min<std::size_t>(text.size(), start_offset + kMaxFileTextBytes)) {
      if (run_used >= max_run) {
        hit_run_cap = true;
        break;
      }
      // Cap law (this file's header, session_push.cpp:10-11 "Caps: 8MiB text per
      // file, 64MiB per run"): both numbers are HARD bounds on the bytes CUT, not
      // loop-entry tests. The per-file bound is applied to the chunk size here, so
      // rec.offset can never land past start_offset + kMaxFileTextBytes and no
      // whole chunk of overshoot is ever pushed beyond the 8MiB mark (the entry-only
      // test allowed exactly one chunk past it — the law said otherwise).
      const std::size_t file_left =
          static_cast<std::size_t>(start_offset + kMaxFileTextBytes) - rec.offset;
      const std::size_t run_left = static_cast<std::size_t>(max_run - run_used);
      std::size_t maxc = kMaxTextBytes;
      bool cut_by_file = false;
      if (file_left < maxc) {
        maxc = file_left;
        cut_by_file = true;
      }
      if (run_left < maxc)
        maxc = run_left;
      const std::size_t endp = chunk_end(text, rec.offset, maxc);
      if (endp == rec.offset) { // the clamp left no room for one whole UTF-8 sequence
        if (cut_by_file)
          hit_file_cap = true;
        break;
      }
      const std::string chunk = text.substr(rec.offset, endp - rec.offset);
      const std::string sha = sha12(chunk);
      const std::string body = body_build(chunk, f.rel, sha);
      const PostResult pr = http_post(endpoint, token, body, kNetTimeoutS);
      if (pr.down) { // ONE quiet line for the whole run (offline law)
        std::string off = line_offline();
        if (pr.why)
          off += " (why=" + std::to_string(pr.why) + ")";
        log_line(logfile, off);
        last_status = "nuc-offline";
        stop_all = true;
        break;
      }
      const Reply r = classify(pr.status, pr.body);
      if (r == Reply::Accepted || r == Reply::DedupSkip) {
        run_used += endp - rec.offset;
        rec.offset = endp;
        ++chunks;
        continue;
      }
      if (r == Reply::AuthFault) {
        log_line(logfile, line_auth_fault());
        last_status = "auth-401";
        exit_code = run_exit_for(r);
        stop_all = true;
        break;
      }
      if (r == Reply::QueueFull) { // natural backpressure: quiet, resumes next tick
        log_line(logfile, "queue full at memoryd — retry-later, offsets NOT advanced, resumes next "
                          "tick (natural backpressure)");
        last_status = "queue-full";
        stop_all = true;
        break;
      }
      if (r == Reply::EndpointAbsent) {
        log_line(logfile,
                 "endpoint not live yet (HTTP 404 on /api/ingest) — self-heals when memoryd lands");
        last_status = "endpoint-absent";
        stop_all = true;
        break;
      }
      // Rejected: counted, offsets NOT advanced (self-heals next tick).
      std::string btrim;
      for (char c : pr.body) {
        if (c == '\r' || c == '\n')
          c = ' ';
        btrim.push_back(c);
      }
      if (btrim.size() > 120)
        btrim = btrim.substr(0, 120) + "...";
      log_line(logfile, "server rejected/HTML/garbage (HTTP " + std::to_string(pr.status) +
                            " body=" + btrim + ") — treated as failure, offsets NOT advanced");
      if (last_status == "ok")
        last_status = "server-rejected";
      break;
    }
    // Which cap stopped this file — the log says what actually happened. With the
    // hard clamp above, rec.offset lands exactly on start_offset + kMaxFileTextBytes
    // when the file cap stops it; hit_file_cap additionally covers the stop at a
    // boundary a few bytes short (the clamp left no room for one whole UTF-8
    // sequence), which the arithmetic test alone would miss.
    if (chunks > 0 && !hit_run_cap && rec.offset < text.size() &&
        (rec.offset - start_offset >= kMaxFileTextBytes || hit_file_cap)) {
      log_line(logfile, "file text cap (" + std::to_string(kMaxFileTextBytes >> 20) +
                            "MiB) reached for " + f.key +
                            " — rest carried to next tick (normal)");
    }
    if (hit_run_cap) {
      log_line(logfile,
               "run text cap (" + std::to_string(max_run >> 20) + "MiB) reached — remaining text "
               "carried to next tick (normal)");
      if (last_status == "ok")
        last_status = "run-cap-partial";
    }
    idx[f.key] = rec;
    if (chunks > 0) {
      log_line(logfile, "pushed " + std::to_string(chunks) + " chunks from " + f.key +
                            " (offset now " + std::to_string(rec.offset) + "/" +
                            std::to_string(text.size()) + ")");
    }
    if (rec.offset >= text.size())
      att_file_work(f, text, true); // it became complete this tick
  }

  // ---- [ATT] the bytes themselves -------------------------------------------------
  // Everything the walked sessions referenced, resolved against the attachment store
  // and shipped content-addressed. The reference is the address; the receiver
  // verifies by hashing the assembly, so nothing here is taken on trust and nothing
  // that cannot be found is quietly passed off as pushed — the missing set is
  // counted and sampled in the log every tick it stays missing.
  std::size_t att_found = 0, att_missing = 0, att_sent = 0, att_deferred = 0, att_bad = 0;
  std::vector<std::string> missing_sample;
  if (want_att) {
    std::vector<std::string> att_nf;
    const auto objs = walk_attachment_store(att_roots, att_nf, 6);
    for (const auto& s : att_nf)
      log_line(logfile, s);
    std::map<std::string, const Walked*> by_hex;
    for (const auto& o : objs) {
      std::string hex = std::filesystem::path(o.key).filename().string();
      if (hex.size() == 64)
        by_hex.emplace(hex, &o);
    }
    std::uint64_t obj_used = 0;
    bool ran_capped = false;
    for (const std::string& hex : refs_seen) {
      if (stop_all)
        break;
      const auto it = by_hex.find(hex);
      if (it == by_hex.end()) {
        ++att_missing;
        if (missing_sample.size() < 5)
          missing_sample.push_back(hex);
        continue;
      }
      ++att_found;
      ObjRec& rec = obj_idx[hex];
      rec.hex = hex;
      if (rec.size != it->second->size) { // same address, different size: start over
        rec.pushed = 0;
        rec.size = it->second->size;
      }
      if (rec.pushed >= rec.size && rec.size > 0)
        continue; // done, recorded
      if (!it->second->mtime.empty() &&
          now_s - std::atoll(it->second->mtime.c_str()) < kFreshSec) {
        ++att_deferred; // may be mid-write; the hash would say "corrupt" for a half file
        continue;
      }
      if (obj_used >= kMaxRunObjectBytes) {
        ran_capped = true;
        break;
      }
      std::string bytes, why;
      if (!read_whole_file(it->second->key, bytes, why, fleet::wire::kMaxObjectBytes)) {
        ++att_bad;
        log_line(logfile, "attachment unreadable (NOT pushed, retry next tick): sha256:" + hex +
                              " — " + why);
        continue;
      }
      // Verify against the name before spending a byte of network on it. An object
      // whose bytes do not hash to its own filename is corrupt in the LOCAL store:
      // shipping it would launder a broken blob into the fleet under a good address.
      const std::string got = fleet::store::sha256_hex(bytes);
      if (got != hex) {
        ++att_bad;
        log_line(logfile, "LOUD: attachment in the local store does not hash to its own name "
                          "(NOT pushed): expected sha256:" +
                              hex + " got " + got + " (" + std::to_string(bytes.size()) +
                              " bytes at " + it->second->key + ")");
        continue;
      }
      const std::size_t total = fleet::wire::chunk_count(bytes.size());
      std::size_t n = static_cast<std::size_t>(rec.pushed / fleet::wire::kChunkRaw);
      for (; n < total; ++n) {
        if (obj_used >= kMaxRunObjectBytes) {
          ran_capped = true;
          break;
        }
        const std::string part =
            bytes.substr(n * fleet::wire::kChunkRaw, fleet::wire::kChunkRaw);
        bool ok = false;
        post_lane(fleet::wire::object_body(hex, n + 1, total, bytes.size(), part),
                  "object chunk " + std::to_string(n + 1) + "/" + std::to_string(total) + " of " +
                      hex.substr(0, 12),
                  ok);
        if (!ok)
          break;
        rec.pushed += part.size();
        obj_used += part.size();
      }
      if (rec.pushed >= bytes.size()) {
        ++att_sent;
        log_line(logfile, "pushed attachment sha256:" + hex + " (" + std::to_string(bytes.size()) +
                              " bytes, " + std::to_string(total) + " chunk(s))");
      }
    }
    if (ran_capped) {
      log_line(logfile, "run object cap (64MiB) reached — remaining attachments carried to next "
                        "tick (normal)");
      if (last_status == "ok")
        last_status = "run-cap-partial";
    }
  }

  // atomic state write: sidecar temp + rename, never %TEMP% (TEMP law)
  st.updated = stamp_now();
  st.last_status = last_status;
  st.files.clear();
  for (auto& kv : idx)
    st.files.push_back(kv.second);
  {
    const std::string doc = state_save(st);
    const std::string tmp = statefile + ".tmp";
    std::ofstream o(tmp, std::ios::binary);
    if (!o) {
      // The reason travels with the line: a state write that fails without a
      // reason is a state write nobody can debug (measured 2026-12-13: two
      // task-context runs failed here with no cause on record).
      log_line(logfile, "state temp write failed (" + tmp + ": errno " + std::to_string(errno) +
                            " " + std::strerror(errno) +
                            ") - offsets NOT persisted this run (dedup absorbs)");
      return exit_code;
    }
    o << doc;
    o.close();
    std::error_code ec;
    std::filesystem::rename(tmp, statefile, ec);
    if (ec)
      log_line(logfile,
               "state rename failed: " + ec.message() + " — offsets NOT persisted this run");
  }

  // [ATT] The sending end keeps its own account too: a tick that referenced 40
  // attachments and found 12 is the same failure the audit found at the receiving
  // end, and it is stated here in the same words — counted, sampled, never silent.
  if (want_att) {
    std::string line = "attachments: referenced=" + std::to_string(refs_seen.size()) +
                       " present_locally=" + std::to_string(att_found) +
                       " sent_now=" + std::to_string(att_sent) +
                       " missing_locally=" + std::to_string(att_missing) +
                       " unreadable_or_hash_mismatch=" + std::to_string(att_bad) +
                       " deferred_fresh=" + std::to_string(att_deferred);
    for (std::size_t i = 0; i < missing_sample.size(); ++i)
      line += (i == 0 ? "  missing e.g. " : ",") + missing_sample[i].substr(0, 12);
    if (!missing_sample.empty())
      line += " … (NOT pushed: referenced by a session, absent from " + att_roots[0] + ")";
    log_line(logfile, line);
  }

  {
    att.updated = stamp_now();
    att.last_status = last_status;
    att.refs.assign(refs_seen.begin(), refs_seen.end());
    att.manifests.assign(manifest_done.begin(), manifest_done.end());
    att.objects.clear();
    for (const auto& kv : obj_idx)
      att.objects.push_back(kv.second);
    const std::string doc = att_state_save(att);
    const std::string tmp = att_statefile + ".tmp";
    std::ofstream o(tmp, std::ios::binary);
    if (!o) {
      log_line(logfile,
               "attachment state temp write failed — attachment progress NOT persisted this run "
               "(already-filed chunks dedupe)");
      return exit_code;
    }
    o << doc;
    o.close();
    std::error_code ec;
    std::filesystem::rename(tmp, att_statefile, ec);
    if (ec)
      log_line(logfile, "attachment state rename failed: " + ec.message() +
                            " — attachment progress NOT persisted this run");
  }
  return exit_code;
}
