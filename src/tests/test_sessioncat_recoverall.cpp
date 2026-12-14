// test_sessioncat_recoverall.cpp — the pins for the 2026-12-13 recovery audit.
//
// The audit's question was narrow and absolute: does this tool give back ALL of
// a session's data, and does it say honestly what it cannot give back? Every
// case below is a claim measured against the real corpus (485 files, 847,910
// events) and then frozen here:
//
//   * the classes the first detail road never rendered — system prompts, plans,
//     goals, questions and their answers, images, compaction summaries, titles,
//     models, commands, deliverables, working directories, injected instructions
//     — each one recovered, and each one named in the output;
//   * coverage: whatever is counted but NOT rendered is reported as such, so the
//     surface can never imply it showed everything;
//   * bytes: outputs are LF-only, `dump` writes the session's decoded bytes
//     verbatim (BOM included, hashed, and named), a CRLF payload round-trips
//     byte-exact, and cap_utf8 never splits a UTF-8 sequence;
//   * the reconstruction's silence is over: a stitch/recover "ok" now carries
//     the final newline it invented, the line-ending profile it observed, and the
//     tail lines a full read declared but nobody captured.
//
// Joins the suite through the TEST_SRCS wildcard (no Makefile change).
// Fixture rule: scratch dirs are t_recoverall*/ at the CWD (the repo root) — the
// t_*/ ignore law keeps them out of git, and every case cleans its own dir.
#include "tools/sessioncat.hpp"

#include "core/test.hpp"

#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace sc = fleet::sessioncat;
namespace fs = std::filesystem;

namespace {

void write_binary(const fs::path& p, const std::string& bytes) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

std::string read_binary(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void clean(const fs::path& dir) {
  std::error_code ec;
  fs::remove_all(dir, ec);
}

// One session file, every data class the corpus carries in it. Written as bytes
// so the fixture's line endings are exactly what the tool receives.
const char* kEveryClassSession =
    // The header, with the fields the first road dropped (agentPreset, version,
    // isSeeded) plus the lineage fields.
    R"({"type":"session","id":"rc","version":4,"agentPreset":"standard","isSeeded":true,"origin":"root","depth":0,"createdAt":1,"cwd":"C:\\proj"})" "\n"
    R"({"type":"permission/preset","time":2,"data":{"preset":"workspace-write"}})" "\n"
    R"({"type":"sandbox/mode","time":2,"data":{"mode":"workspace-write"}})" "\n"
    // A system prompt (598 of these in the corpus; none were rendered).
    R"({"type":"system/message","time":3,"data":{"content":[{"type":"text","text":"You are an agent."}],"source":{"kind":"system-prompt"}}})" "\n"
    // The title generator's own system prompt (135 events).
    R"({"type":"session/title-llm-request","time":4,"data":{"system":"Summarize the session in five words."}})" "\n"
    // A real human message and an injected one: same type, different source.
    R"({"type":"user/message","time":5,"data":{"content":[{"type":"text","text":"fix the loader"}],"source":{"kind":"user","form":"text"}}})" "\n"
    R"({"type":"user/message","time":6,"data":{"content":[{"type":"text","text":"<runtime-context/>"}],"source":{"kind":"runtime-context","form":"snapshot"}}})" "\n"
    // Assistant content: reasoning is 86% of it, and an image reference.
    R"({"type":"assistant/message","time":7,"data":{"message":{"role":"assistant","content":[{"type":"reasoning","text":"I will read the file."},{"type":"text","text":"Reading now."}],"source":{"kind":"model","model":"some-model","provider":"some-provider"}}}})" "\n"
    R"({"type":"user/message","time":8,"data":{"content":[{"type":"image","attachment":{"attachmentId":"sha256:fb23f4351421ef1d","mediaType":"image/png","bytes":98765,"width":1568,"height":704,"name":"shot.png"}}],"source":{"kind":"user","form":"text"}}})" "\n"
    // The plan and the goal.
    R"({"type":"todo/write","time":9,"data":{"todos":[{"content":"Read loader.cpp","status":"in_progress"},{"content":"Patch the cache","status":"pending"}]}})" "\n"
    R"({"type":"goal/change","time":10,"data":{"operation":"create","goal":{"id":"g1","objective":"Recover every session class","phase":"active","revision":1}}})" "\n"
    // The question the human answered, on the ask road.
    R"({"type":"tool/call","seq":1,"time":11,"data":{"callId":"aq1","name":"ask_user_question","arguments":"{\"questions\":[{\"id\":\"q1\",\"header\":\"Scope\",\"question\":\"Which loader?\",\"options\":[{\"label\":\"node\"},{\"label\":\"native\"}],\"multi_select\":false}]}"}})" "\n"
    R"({"type":"tool/result","seq":2,"time":12,"data":{"toolCallId":"aq1","isError":false,"content":[{"type":"text","text":"{\"answers\":[{\"id\":\"q1\",\"selected\":[\"native\"],\"custom\":\"the cmake one\"}]}"}]}})" "\n"
    // A second question nobody answered.
    R"({"type":"tool/call","seq":3,"time":13,"data":{"callId":"aq2","name":"ask_user_question","arguments":"{\"questions\":[{\"id\":\"q2\",\"question\":\"Push it?\"}]}"}})" "\n"
    // The approval road: a question and its decision, paired by data.id.
    R"({"type":"approval/asked","time":14,"data":{"id":"ap1","toolName":"run_command","reason":"rm -rf build","callId":"c9"}})" "\n"
    R"({"type":"approval/decided","time":15,"data":{"id":"ap1","outcome":"allowed"}})" "\n"
    // The compaction summary — content that exists nowhere else — plus the prune
    // evidence that says how much context it shadowed.
    R"({"type":"compaction/prune","time":16,"data":{"compactionId":"cp1","shadowedSeqs":[1,2,3]}})" "\n"
    R"({"type":"compaction/summary","time":17,"data":{"compactionId":"cp1","summary":[{"type":"text","text":"## Primary Request\nRecover all data."}]}})" "\n"
    R"({"type":"compaction/prune","time":18,"data":{"compactionId":"cp1","shadowedTokenCount":4200}})" "\n"
    // The rest of the surface.
    R"({"type":"developer/message","time":19,"data":{"message":{"role":"developer","content":[{"type":"tool-addition","toolName":"grep"}]}}})" "\n"
    R"({"type":"session/title","time":20,"data":{"title":"Recovery audit","source":{"kind":"model"}}})" "\n"
    R"({"type":"model/selection","time":21,"data":{"provider":"some-provider","model":"some-model","reason":"user"}})" "\n"
    // The real shape, measured against the corpus: the tool definitions ride on
    // data.header.tools as an ARRAY, and the model on data.header.config.
    R"({"type":"request/header","time":22,"data":{"header":{"config":{"model":"some-model","provider":"some-provider","maxTokens":8192},"tools":[{},{},{}]}}})" "\n"
    R"({"type":"command/run","time":23,"data":{"commandId":"cm1","name":"commit","args":"-a"}})" "\n"
    R"({"type":"deliverables/presented","time":24,"data":{"callId":"d1","files":[{"path":"out/report.md","description":"the findings"}]}})" "\n"
    R"({"type":"working-directory/change","time":25,"data":{"path":"C:\\proj\\sub"}})" "\n"
    R"({"type":"agent/inbox/spliced","time":26,"data":{"inserted":[{"role":"user","content":[{"type":"text","text":"child says: done"}]}]}})" "\n"
    // Structure only the counts can show.
    R"({"type":"step/start","time":27,"data":{"turn":1,"step":1}})" "\n"
    R"({"type":"step/end","time":28,"data":{"turn":1,"step":1}})" "\n";

} // namespace

// ---------------------------------------------------------------------------
// Every class the corpus holds, in one file, comes back named. This is the
// audit's central claim: the first road rendered 4 of 54 event types (38% of the
// events) and reported nothing about the rest.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, detail_recovers_every_data_class) {
  const fs::path dir = "t_recoverall_classes";
  clean(dir);
  fs::create_directories(dir);
  const fs::path f = dir / "rc.jsonl";
  write_binary(f, kEveryClassSession);

  sc::SessionDetail d;
  std::string why;
  FLEET_CHECK(sc::parse_session_detail(f, d, why));

  // Header fields the first road dropped.
  FLEET_CHECK_EQ(d.session_id, std::string("rc"));
  FLEET_CHECK_EQ(d.version, std::string("4"));
  FLEET_CHECK_EQ(d.agent_preset, std::string("standard"));
  FLEET_CHECK(d.is_seeded);
  FLEET_CHECK_EQ(d.cwd, std::string("C:\\proj"));

  // System prompts: the session's own and the title generator's, plus the
  // injected inbox message — three different origins, all system-role.
  std::set<std::string> sys_kinds;
  bool found_agent_prompt = false;
  for (const auto& m : d.system_messages) {
    sys_kinds.insert(m.source_kind);
    if (m.text == "You are an agent.")
      found_agent_prompt = true;
  }
  FLEET_CHECK(found_agent_prompt);
  FLEET_CHECK(sys_kinds.count("system-prompt") != 0);
  FLEET_CHECK(sys_kinds.count("title-llm-request") != 0);
  FLEET_CHECK(sys_kinds.count("agent-inbox/spliced") != 0);

  // A real human message stays distinguishable from an injected one.
  bool human = false;
  bool injected = false;
  for (const auto& m : d.user_messages) {
    if (m.source_kind == "user")
      human = true;
    if (m.source_kind == "runtime-context")
      injected = true;
  }
  FLEET_CHECK(human);
  FLEET_CHECK(injected);

  // Reasoning is recovered and labelled, never merged into the answer.
  FLEET_CHECK(!d.assistant_messages.empty());
  bool has_reasoning = false;
  for (const auto& it : d.assistant_messages.front().items)
    if (it.kind == "reasoning" && it.text == "I will read the file.")
      has_reasoning = true;
  FLEET_CHECK(has_reasoning);
  FLEET_CHECK_EQ(d.assistant_messages.front().model, std::string("some-model"));

  // Plan, goal, title, model, command, deliverable, working directory, state.
  FLEET_CHECK_EQ(d.plans.size(), std::size_t(1));
  FLEET_CHECK_EQ(d.plans.front().todos.size(), std::size_t(2));
  FLEET_CHECK_EQ(d.plans.front().todos.front().status, std::string("in_progress"));
  FLEET_CHECK_EQ(d.goals.size(), std::size_t(1));
  FLEET_CHECK_EQ(d.goals.front().objective, std::string("Recover every session class"));
  FLEET_CHECK_EQ(d.goals.front().revision, 1LL);
  FLEET_CHECK_EQ(d.titles.size(), std::size_t(1));
  FLEET_CHECK_EQ(d.titles.front().title, std::string("Recovery audit"));
  FLEET_CHECK(d.models.size() >= 2); // model/selection AND request/header
  bool saw_tool_count = false;
  for (const auto& m : d.models)
    if (m.tools == 3) // data.header.tools counted from the array
      saw_tool_count = true;
  FLEET_CHECK(saw_tool_count);
  FLEET_CHECK_EQ(d.commands.size(), std::size_t(1));
  FLEET_CHECK_EQ(d.deliverables.size(), std::size_t(1));
  FLEET_CHECK_EQ(d.deliverables.front().path, std::string("out/report.md"));
  FLEET_CHECK_EQ(d.workdirs.size(), std::size_t(1));
  FLEET_CHECK_EQ(d.states.size(), std::size_t(2));
  FLEET_CHECK_EQ(d.developer_messages.size(), std::size_t(1));

  // The compaction summary, with the prune evidence attached to its summary.
  FLEET_CHECK_EQ(d.compactions.size(), std::size_t(1));
  FLEET_CHECK(d.compactions.front().text.find("Recover all data.") != std::string::npos);
  FLEET_CHECK_EQ(d.compactions.front().shadowed_tokens, 4200LL);

  clean(dir);
}

// ---------------------------------------------------------------------------
// Questions and answers, paired on both roads — and the case that matters most:
// a question nobody answered is REPORTED, not dropped. An abandonment is data.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, questions_pair_and_unanswered_ones_are_reported) {
  const fs::path dir = "t_recoverall_qa";
  clean(dir);
  fs::create_directories(dir);
  const fs::path f = dir / "rc.jsonl";
  write_binary(f, kEveryClassSession);

  sc::SessionDetail d;
  std::string why;
  FLEET_CHECK(sc::parse_session_detail(f, d, why));

  // ask_user_question q1 (answered) + q2 (never answered) + approval ap1.
  FLEET_CHECK_EQ(d.questions.size(), std::size_t(3));
  std::set<std::string> answered_ids;
  const sc::DetailAnswer* un = nullptr;
  const sc::DetailAnswer* ans = nullptr;
  for (const auto& a : d.answers) {
    if (a.answered) {
      answered_ids.insert(a.origin + "|" + (a.question_id.empty() ? a.call_id : a.question_id));
      if (a.question_id == "q1")
        ans = &a;
    } else if (a.question_id == "q2") {
      un = &a;
    }
  }
  FLEET_CHECK(ans != nullptr);
  if (ans != nullptr) {
    FLEET_CHECK(ans->selected.find("native") != std::string::npos);
    FLEET_CHECK_EQ(ans->custom, std::string("the cmake one"));
    FLEET_CHECK_EQ(ans->call_id, std::string("aq1"));
  }
  FLEET_CHECK(un != nullptr); // q2 has no answer event anywhere in the file
  FLEET_CHECK(answered_ids.count("approval|ap1") != 0);
  bool approval_ok = false;
  for (const auto& a : d.answers)
    if (a.origin == "approval" && a.outcome == "allowed")
      approval_ok = true;
  FLEET_CHECK(approval_ok);

  // The question itself kept its offered options and its multi_select flag.
  bool q1_ok = false;
  for (const auto& q : d.questions)
    if (q.id == "q1" && q.header == "Scope" && q.options.find("node") != std::string::npos)
      q1_ok = true;
  FLEET_CHECK(q1_ok);

  clean(dir);
}

// ---------------------------------------------------------------------------
// Coverage: what the file holds against what the surface rendered. A session is
// never allowed to look fully rendered when it is not.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, coverage_reports_what_it_does_not_render) {
  const fs::path dir = "t_recoverall_coverage";
  clean(dir);
  fs::create_directories(dir);
  const fs::path f = dir / "rc.jsonl";
  write_binary(f, kEveryClassSession);

  sc::SessionDetail d;
  std::string why;
  FLEET_CHECK(sc::parse_session_detail(f, d, why));

  // One parsed event per non-empty line — no line silently eaten, none doubled.
  std::size_t fixture_lines = 0;
  for (std::size_t i = 0; i < std::string(kEveryClassSession).size(); ++i)
    if (std::string(kEveryClassSession)[i] == '\n')
      ++fixture_lines;
  FLEET_CHECK_EQ(d.total_events, fixture_lines);
  FLEET_CHECK(d.total_events > 25);
  FLEET_CHECK(d.event_types.count("step/start") != 0);
  FLEET_CHECK_EQ(d.event_types["step/start"], std::size_t(1));
  // step/start is structure the surface counts and does not render: it must show
  // up in the unrendered tally, never silently.
  FLEET_CHECK(d.unrendered_types.count("step/start") != 0);
  FLEET_CHECK(d.unrendered_events > 0);
  // And a type the surface DOES render must not be listed there.
  FLEET_CHECK(d.unrendered_types.count("user/message") == 0);
  // Nothing is invented: unrendered is a subset of what is in the file.
  FLEET_CHECK(d.unrendered_events <= d.total_events);

  clean(dir);
}

// ---------------------------------------------------------------------------
// An image in a session file is a REFERENCE. The surface names the reference and
// says plainly that the pixels are not in this file — it never implies it
// recovered bytes it does not have.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, image_items_are_references_and_say_so) {
  const fs::path dir = "t_recoverall_image";
  clean(dir);
  fs::create_directories(dir);
  const fs::path f = dir / "rc.jsonl";
  write_binary(f, kEveryClassSession);

  sc::SessionDetail d;
  std::string why;
  FLEET_CHECK(sc::parse_session_detail(f, d, why));

  FLEET_CHECK_EQ(d.images.size(), std::size_t(1));
  const sc::DetailImage& im = d.images.front();
  FLEET_CHECK_EQ(im.a.attachment_id, std::string("sha256:fb23f4351421ef1d"));
  FLEET_CHECK_EQ(im.a.media_type, std::string("image/png"));
  FLEET_CHECK_EQ(im.a.bytes, 98765LL);
  FLEET_CHECK_EQ(im.a.width, 1568LL);
  FLEET_CHECK_EQ(im.a.height, 704LL);
  FLEET_CHECK_EQ(im.a.name, std::string("shot.png"));
  FLEET_CHECK_EQ(im.from, std::string("user/message"));

  // The JSON field that carries the honesty, asserted on the serialized shape.
  const std::string js = sc::detail_attachment_json(im.a).dump();
  FLEET_CHECK(js.find("\"bytes_in_session_file\":false") != std::string::npos);
  FLEET_CHECK(js.find("sha256:fb23f4351421ef1d") != std::string::npos);

  clean(dir);
}

// ---------------------------------------------------------------------------
// The caps are UTF-8 safe: a cap that lands inside a multi-byte character cuts
// BEFORE it. Half a character in a JSON string is invalid UTF-8, and one invalid
// byte poisons the whole document for every downstream consumer.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, cap_utf8_never_splits_a_multibyte_sequence) {
  const std::string s = "aé漢z"; // 1 + 2 + 3 + 1 bytes
  bool capped = false;
  FLEET_CHECK_EQ(sc::cap_utf8(s, 2, capped), std::string("a"));
  FLEET_CHECK(capped);
  capped = false;
  FLEET_CHECK_EQ(sc::cap_utf8(s, 3, capped), std::string("aé"));
  capped = false;
  FLEET_CHECK_EQ(sc::cap_utf8(s, 100, capped), s);
  FLEET_CHECK(!capped); // under the cap: returned unchanged, and NOT flagged

  // Every prefix the tool can produce is valid UTF-8: no continuation byte is
  // ever left standing without its lead byte.
  for (std::size_t cap = 0; cap <= s.size(); ++cap) {
    bool c2 = false;
    const std::string out = sc::cap_utf8(s, cap, c2);
    FLEET_CHECK(out.size() <= cap);
    std::size_t i = 0;
    while (i < out.size()) {
      const unsigned char b = static_cast<unsigned char>(out[i]);
      std::size_t need = b < 0x80 ? 1 : (b >= 0xF0 ? 4 : (b >= 0xE0 ? 3 : 2));
      FLEET_CHECK(i + need <= out.size()); // the whole sequence is present
      i += need;
    }
  }
}

// ---------------------------------------------------------------------------
// image-b64 needs BOTH strict base64 and an image magic in the decoded bytes.
// The audit's suspicion was that a 64-char sha256 hex string (all characters in
// the base64 alphabet) could trip the tag; it cannot, and this proves why: every
// magic needs a first character that is not a hex digit. Frozen as a regression
// pin so a future "loosening" of the sniff has to answer this case.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, image_b64_requires_the_magic_not_just_base64_shape) {
  const char* hex64 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
  std::string magic;
  FLEET_CHECK(!sc::image_b64(hex64, magic));
  FLEET_CHECK(!sc::image_b64(std::string(4096, 'a'), magic)); // base64 shape, no magic
  FLEET_CHECK(!sc::image_b64("not base64 at all !!", magic));
  // The 8-byte PNG signature, base64-encoded: the positive control.
  FLEET_CHECK(sc::image_b64("iVBORw0KGgo=", magic));
  FLEET_CHECK(!magic.empty());
  // A data: URI whose declared type is a lie still needs the magic in the bytes.
  FLEET_CHECK(!sc::image_b64("data:image/png;base64,0123456789abcdef", magic));
}

// ---------------------------------------------------------------------------
// dump: the whole-session road. events.jsonl is the session's decoded bytes
// VERBATIM — including a leading BOM the parse roads strip — and the manifest's
// hashes are the hashes of those bytes. If this ever diverges, the recovery lied.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, dump_writes_verbatim_bytes_and_hashes_them) {
  const fs::path dir = "t_recoverall_dump";
  const fs::path out_dir = "t_recoverall_dump_out";
  clean(dir);
  clean(out_dir);
  fs::create_directories(dir);
  const std::string body = std::string("\xEF\xBB\xBF", 3) + kEveryClassSession;
  const fs::path f = dir / "rc.jsonl";
  write_binary(f, body);

  sc::DumpReport rep;
  std::string why;
  FLEET_CHECK(sc::dump_session(f, out_dir, rep, why));

  const std::string events = read_binary(out_dir / "events.jsonl");
  FLEET_CHECK_EQ(events, body); // byte-for-byte, BOM and all
  FLEET_CHECK(rep.bom_present);  // ... and the manifest says so
  FLEET_CHECK_EQ(rep.stream_sha256, sc::sha256_hex(body));
  FLEET_CHECK_EQ(rep.file_sha256, sc::sha256_hex(body)); // uncompressed: same bytes
  FLEET_CHECK_EQ(rep.decoded_bytes, static_cast<std::uint64_t>(body.size()));

  const std::string manifest = read_binary(out_dir / "manifest.json");
  FLEET_CHECK(manifest.find(rep.stream_sha256) != std::string::npos);
  FLEET_CHECK(manifest.find("\"bom_in_decoded_stream\":true") != std::string::npos);
  FLEET_CHECK(manifest.find("\"step/start\"") != std::string::npos); // per-type counts

  const std::string transcript = read_binary(out_dir / "transcript.txt");
  FLEET_CHECK(transcript.find("[1] session rc") != std::string::npos);
  FLEET_CHECK(transcript.find("You are an agent.") != std::string::npos);
  FLEET_CHECK(transcript.find("reasoning") != std::string::npos);
  FLEET_CHECK(transcript.find("plan (todo/write") != std::string::npos);
  FLEET_CHECK(transcript.find("question [ask_user_question] q1") != std::string::npos);
  FLEET_CHECK(transcript.find("UNANSWERED [ask_user_question] q2") != std::string::npos);
  FLEET_CHECK(transcript.find("compaction summary cp1") != std::string::npos);
  FLEET_CHECK(transcript.find("reference only: sha256:fb23f4351421ef1d") != std::string::npos);
  // A transcript is text: it is LF-only on every platform (no CR of any kind).
  FLEET_CHECK(transcript.find('\r') == std::string::npos);

  clean(dir);
  clean(out_dir);
}

// ---------------------------------------------------------------------------
// The quarantine law rides on the new road: recovery output may not land inside
// the directory holding the session file, so a recovery can never be mistaken
// for corpus evidence.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, dump_refuses_to_write_inside_the_session_directory) {
  const fs::path dir = "t_recoverall_refuse";
  clean(dir);
  fs::create_directories(dir / "deep");
  const fs::path f = dir / "rc.jsonl";
  write_binary(f, kEveryClassSession);

  sc::DumpReport rep;
  std::string why;
  FLEET_CHECK(!sc::dump_session(f, dir / "deep" / "out", rep, why));
  FLEET_CHECK(why.find("refusing") != std::string::npos);
  FLEET_CHECK(!fs::exists(dir / "deep" / "out"));

  // The same session, a legal destination: works.
  const fs::path legal = "t_recoverall_refuse_out";
  clean(legal);
  FLEET_CHECK(sc::dump_session(f, legal, rep, why));
  FLEET_CHECK(fs::exists(legal / "manifest.json"));

  clean(dir);
  clean(legal);
}

// ---------------------------------------------------------------------------
// The reconstruction says what it invented. A numbered read cannot see whether
// the file's last line was terminated; until this pass the report said "ok" and
// wrote a byte the original did not have. Measured on the corpus: mcp.json, 167
// bytes on disk ending WITHOUT a newline, recovered as 168 with no comment.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, recover_reports_the_final_newline_it_invented) {
  const fs::path dir = "t_recoverall_nl";
  clean(dir);
  fs::create_directories(dir);
  {
    std::string body;
    body += R"({"type":"session","id":"nl","createdAt":1,"cwd":"C:\\proj"})" "\n";
    // A CRLF file with NO trailing newline: "a\r\nb" (4 bytes on disk).
    body +=
        R"({"type":"tool/call","seq":1,"time":10,"data":{"callId":"w1","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\crlf.txt\",\"content\":\"a\\r\\nb\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":2,"time":11,"data":{"toolCallId":"w1","isError":false}})" "\n";
    write_binary(dir / "nl.jsonl", body);
  }

  std::vector<sc::RecoverEvent> evs;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "crlf.txt", evs, why));
  std::string out;
  sc::RecoverReport rep;
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Ok);

  // The join terminates every line, so the recovered bytes carry a final \n the
  // original lacked — and the report now states that, plus the other hash.
  FLEET_CHECK_EQ(out, std::string("a\r\nb\n"));
  FLEET_CHECK(rep.fidelity.assumes_final_newline);
  FLEET_CHECK_EQ(rep.fidelity.line_endings, std::string("crlf")); // not "mixed": the
  // invented terminator is excluded from the profile, so a CRLF file still
  // reports itself CRLF
  FLEET_CHECK_EQ(rep.fidelity.crlf_lines, std::size_t(1));
  FLEET_CHECK_EQ(rep.fidelity.held_through_line, std::size_t(2));
  FLEET_CHECK_EQ(rep.fidelity.alt_sha256_without_final_newline, sc::sha256_hex("a\r\nb"));
  bool said_it = false;
  for (const auto& n : rep.fidelity.notes)
    if (n.find("INVENTED") != std::string::npos)
      said_it = true;
  FLEET_CHECK(said_it);

  clean(dir);
}

// ---------------------------------------------------------------------------
// The other half of the same coin: when the original DID end with a newline, the
// recovery is byte-identical, CRLF preserved. A read line keeps its own "\r", so
// joining with "\n" reproduces CRLF exactly — this is the case that must never
// regress into a normalized LF file.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, crlf_payload_round_trips_byte_exact) {
  const fs::path dir = "t_recoverall_crlf";
  clean(dir);
  fs::create_directories(dir);
  {
    std::string body;
    body += R"({"type":"session","id":"cf","createdAt":1,"cwd":"C:\\proj"})" "\n";
    body +=
        R"({"type":"tool/call","seq":1,"time":10,"data":{"callId":"w1","name":"write","arguments":"{\"file_path\":\"C:\\\\proj\\\\exact.txt\",\"content\":\"line1\\r\\nline2\\r\\n\"}"}})" "\n";
    body += R"({"type":"tool/result","seq":2,"time":11,"data":{"toolCallId":"w1","isError":false}})" "\n";
    write_binary(dir / "cf.jsonl", body);
  }
  std::vector<sc::RecoverEvent> evs;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "exact.txt", evs, why));
  std::string out;
  sc::RecoverReport rep;
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(out, std::string("line1\r\nline2\r\n")); // 16 bytes, every \r kept
  FLEET_CHECK_EQ(sc::sha256_hex(out), sc::sha256_hex("line1\r\nline2\r\n"));
  FLEET_CHECK_EQ(rep.fidelity.line_endings, std::string("crlf"));

  clean(dir);
}

// ---------------------------------------------------------------------------
// A full read declares how many lines the file had. When the reconstruction
// holds fewer, the tail was never captured — invisible to the gap test, which
// only looks inside [1..max_number].
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, declared_line_count_exposes_an_uncaptured_tail) {
  const fs::path dir = "t_recoverall_tail";
  clean(dir);
  fs::create_directories(dir);
  {
    std::string body;
    body += R"({"type":"session","id":"tl","createdAt":1,"cwd":"C:\\proj"})" "\n";
    // A read that says the file has 5 lines and carries all 5.
    body +=
        R"({"type":"tool/result","seq":1,"time":10,"data":{"toolCallId":"r1","content":[{"type":"text","text":"C:\\\\proj\\\\t.txt</path>\\n<type>file</type>\\n<content>\\n1: a\\n2: b\\n3: c\\n4: d\\n5: e"}],"meta":{"path":"C:\\\\proj\\\\t.txt","offset":1,"totalLines":5,"lines":[{"number":1,"text":"a"},{"number":2,"text":"b"},{"number":3,"text":"c"},{"number":4,"text":"d"},{"number":5,"text":"e"}]}}})" "\n";
    // A later partial read of the first 3 lines: the state keeps all 5 numbers,
    // so nothing looks broken — and the 5-line declaration must still be carried.
    body +=
        R"({"type":"tool/result","seq":2,"time":20,"data":{"toolCallId":"r2","content":[{"type":"text","text":"C:\\\\proj\\\\t.txt</path>\\n<type>file</type>\\n<content>\\n1: a\\n2: b\\n3: c"}],"meta":{"path":"C:\\\\proj\\\\t.txt","offset":1,"totalLines":5,"lines":[{"number":1,"text":"a"},{"number":2,"text":"b"},{"number":3,"text":"c"}]}}})" "\n";
    write_binary(dir / "tl.jsonl", body);
  }
  std::vector<sc::RecoverEvent> evs;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "t.txt", evs, why));
  std::string out;
  sc::RecoverReport rep;
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Ok);
  FLEET_CHECK_EQ(rep.fidelity.declared_total_lines, 5LL);
  FLEET_CHECK_EQ(rep.fidelity.held_through_line, std::size_t(5));
  FLEET_CHECK_EQ(rep.fidelity.missing_tail_lines, std::size_t(0));
  FLEET_CHECK_EQ(out, std::string("a\nb\nc\nd\ne\n"));
  // An LF lineage stays LF: the profile is read from the evidence, not guessed.
  FLEET_CHECK_EQ(rep.fidelity.line_endings, std::string("lf"));
  FLEET_CHECK_EQ(rep.fidelity.crlf_lines, std::size_t(0));
  clean(dir);
}

// ---------------------------------------------------------------------------
// A PARTIAL read states the file's length too. The audit caught this road on a
// real target — one read, offset 1, 70 lines returned, data.meta.totalLines 84,
// nothing else in the session — and the reconstruction returned those 70 lines
// with status `ok`. The 14 lines nobody captured are gaps; the declaration was
// sitting in the event. Both roads must now say so and refuse.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, partial_read_of_a_longer_file_is_gaps_not_ok) {
  const fs::path dir = "t_recoverall_partial";
  clean(dir);
  fs::create_directories(dir);
  {
    std::string body;
    body += R"({"type":"session","id":"pp","createdAt":1,"cwd":"C:\\proj"})" "\n";
    body +=
        R"({"type":"tool/result","seq":1,"time":10,"data":{"toolCallId":"r1","content":[{"type":"text","text":"head"}],"meta":{"path":"C:\\\\proj\\\\long.txt","offset":1,"totalLines":5,"lines":[{"number":1,"text":"a"},{"number":2,"text":"b"},{"number":3,"text":"c"}]}}})" "\n";
    write_binary(dir / "pp.jsonl", body);
  }
  std::vector<sc::RecoverEvent> evs;
  std::string why;
  FLEET_CHECK(sc::collect_recover_events(dir, "long.txt", evs, why));
  std::string out;
  sc::RecoverReport rep;
  FLEET_CHECK(sc::replay_recover(evs, out, rep) == sc::RecoverStatus::Gaps);
  FLEET_CHECK_EQ(rep.fidelity.declared_total_lines, 5LL);
  FLEET_CHECK_EQ(rep.fidelity.missing_tail_lines, std::size_t(2));
  FLEET_CHECK(rep.gap_numbers.size() >= 2);
  bool tail_named = false;
  for (std::size_t g : rep.gap_numbers)
    if (g == 4 || g == 5)
      tail_named = true;
  FLEET_CHECK(tail_named);
  // The --allow-gaps materialization preserves numbering: 5 lines, the last two
  // empty, never a silently shorter file.
  FLEET_CHECK_EQ(out, std::string("a\nb\nc\n\n\n"));

  // The stitcher, same evidence: Gaps, not Ok.
  sc::BlockChunk c;
  c.session = "pp";
  c.file = "pp.jsonl";
  c.line = 2;
  c.path = "C:\\proj\\long.txt";
  c.offset = 1;
  c.total_lines = 5;
  c.lines[1] = "a";
  c.lines[2] = "b";
  c.lines[3] = "c";
  std::string sbytes;
  sc::StitchReport srep;
  FLEET_CHECK(sc::stitch_chunks({c}, sbytes, srep) == sc::StitchStatus::Gaps);
  FLEET_CHECK(srep.gap_numbers.size() >= 2);
  // A refusal still has to say something useful: the figures describe the
  // evidence in hand, and no bytes were written, so no terminator was invented.
  FLEET_CHECK_EQ(srep.fidelity.declared_total_lines, 5LL);
  FLEET_CHECK_EQ(srep.fidelity.held_through_line, std::size_t(3));
  FLEET_CHECK_EQ(srep.fidelity.missing_tail_lines, std::size_t(2));
  FLEET_CHECK(!srep.fidelity.assumes_final_newline);
  FLEET_CHECK(srep.fidelity.line_endings == "lf");
  FLEET_CHECK(sbytes.empty());

  clean(dir);
}

// ---------------------------------------------------------------------------
// The date bounds of `search`: --since DATE means the FIRST millisecond of that
// day (the old call site compensated for parse_as_of's end-of-day answer with
// "- 86400000 + 1000" and landed 999 ms inside the day, silently dropping a
// session that ended in the day's first second); --until DATE means the last.
// ---------------------------------------------------------------------------
FLEET_CASE(sessioncat, date_bounds_are_the_whole_day_in_utc) {
  long long v = 0;
  std::string why;
  FLEET_CHECK(sc::parse_day_start("2026-12-13", v, why));
  FLEET_CHECK_EQ(v, 1797120000000LL); // 2026-12-13T00:00:00.000Z
  FLEET_CHECK(sc::parse_as_of("2026-12-13", v, why));
  FLEET_CHECK_EQ(v, 1797206399999LL); // 2026-12-13T23:59:59.999Z
  FLEET_CHECK(sc::parse_day_start("2026-12-13T00:00:00", v, why) == false); // not accepted
  FLEET_CHECK(sc::parse_day_start("1797120000000", v, why));                // an instant passes
  FLEET_CHECK_EQ(v, 1797120000000LL);
}
