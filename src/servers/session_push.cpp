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
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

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
  std::vector<std::string> roots{"C:\\Users\\Yonneh\\.dsh\\sessions"};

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
    } else {
      std::fprintf(stderr, "pusher: unknown arg: %s\n", a.c_str());
      return 1;
    }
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

  // discover (READ-ONLY walk; belt-guard notices logged verbatim)
  std::vector<std::string> nf;
  const auto files = walk_roots(roots, nf, 12);
  for (const auto& s : nf)
    log_line(logfile, s);

  const long long now_s = static_cast<long long>(std::time(nullptr));
  bool stop_all = false;
  int exit_code = 0;
  std::string last_status = "ok";
  std::uint64_t run_used = 0;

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
    if (f.size > kMaxCompressedFile) {
      log_line(logfile,
               "skip file (compressed size above whole-decode bound, NOT pushed this tick): " +
                   f.key);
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
    if (!zstd_decode_all(raw, text, derr)) {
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
      continue;
    }
    if (rec.offset >= text.size()) {
      idx[f.key] = rec;
      continue;
    } // silent: fully pushed

    int chunks = 0;
    bool hit_run_cap = false;
    bool hit_file_cap = false;
    const std::size_t start_offset = rec.offset;
    while (rec.offset < std::min<std::size_t>(text.size(), start_offset + kMaxFileTextBytes)) {
      if (run_used >= kMaxRunTextBytes) {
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
      const std::size_t run_left = static_cast<std::size_t>(kMaxRunTextBytes - run_used);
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
      log_line(logfile, "file text cap (8MiB) reached for " + f.key +
                            " — rest carried to next tick (normal)");
    }
    if (hit_run_cap) {
      log_line(logfile,
               "run text cap (64MiB) reached — remaining text carried to next tick (normal)");
      if (last_status == "ok")
        last_status = "run-cap-partial";
    }
    idx[f.key] = rec;
    if (chunks > 0) {
      log_line(logfile, "pushed " + std::to_string(chunks) + " chunks from " + f.key +
                            " (offset now " + std::to_string(rec.offset) + "/" +
                            std::to_string(text.size()) + ")");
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
      log_line(logfile, "state temp write failed — offsets NOT persisted this run (dedup absorbs)");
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
  return exit_code;
}
