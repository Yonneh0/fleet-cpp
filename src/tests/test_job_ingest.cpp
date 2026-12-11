// Job-frame + envelope suite (OQ-37 input leg, OQ-51 payload law as read from
// the landed validator). Fixtures with delimiter bytes are assembled from hex;
// raw-text comparisons use FLEET_CHECK, never the value-printing CHECK_EQ.

#include "core/honesty.hpp"
#include "core/ingest.hpp"
#include "core/job.hpp"
#include "core/json.hpp"
#include "core/test.hpp"

#include <string>

namespace {

constexpr unsigned char kLt = 0x3c;
constexpr unsigned char kGt = 0x3e;
constexpr unsigned char kVb = 0x7c;

std::string mk(std::initializer_list<int> bs) {
    std::string s;
    for (int b : bs) s.push_back(static_cast<char>(static_cast<unsigned char>(b)));
    return s;
}
std::string markerRun() { return mk({kLt, kVb}) + "im_start" + mk({kVb, kGt}); }

constexpr const char* kGoodHeader =
    "{\"job\":\"p4-rehearsal\",\"chunk_total\":3,\"chunk_index\":1,"
    "\"env_sha\":\"a0b1c2d3e4f5\"}";

std::string frame(const std::string& header, const std::string& fuel) {
    return header + "\n" + fuel;
}

// All members named, so the suite stays warning-clean under -Wextra.
fleet::ingest::Payload pay(std::string text, std::string sha = std::string(),
                           std::string session = std::string()) {
    fleet::ingest::Payload p;
    p.text = text;
    p.sha = sha;
    p.session = session;
    return p;
}

} // namespace

FLEET_CASE(job, well_formed_frame_parses) {
    const std::string in = frame(kGoodHeader, "line one\nline two\n");
    const fleet::job::Parsed p = fleet::job::parseStream(in);
    FLEET_CHECK(p.ok);
    FLEET_CHECK(p.exit_class == fleet::job::ExitClass::kAcceptedAll);
    FLEET_CHECK_EQ(p.header.job, std::string("p4-rehearsal"));
    FLEET_CHECK_EQ(p.header.chunk_total, uint64_t(3));
    FLEET_CHECK_EQ(p.header.chunk_index, uint64_t(1));
    FLEET_CHECK_EQ(p.header.env_sha, std::string("a0b1c2d3e4f5"));
    FLEET_CHECK(p.fuel == "line one\nline two\n");
}

FLEET_CASE(job, no_header_terminator_refuses) {
    const fleet::job::Parsed p = fleet::job::parseStream(std::string(kGoodHeader));
    FLEET_CHECK(!p.ok);
    FLEET_CHECK(p.exit_class == fleet::job::ExitClass::kInputInvalid);
}

FLEET_CASE(job, header_not_json_refuses) {
    const fleet::job::Parsed p = fleet::job::parseStream("not json\nfuel\n");
    FLEET_CHECK(!p.ok);
    FLEET_CHECK(p.exit_class == fleet::job::ExitClass::kInputInvalid);
}

FLEET_CASE(job, header_not_object_refuses) {
    const fleet::job::Parsed p = fleet::job::parseStream("[1,2]\nfuel\n");
    FLEET_CHECK(!p.ok);
}

FLEET_CASE(job, duplicate_header_keys_refuse) {
    const std::string h =
        "{\"job\":\"a\",\"job\":\"b\",\"chunk_total\":1,\"chunk_index\":0,"
        "\"env_sha\":\"a0b1c2d3e4f5\"}";
    const fleet::job::Parsed p = fleet::job::parseStream(frame(h, "fuel\n"));
    FLEET_CHECK(!p.ok);
}

FLEET_CASE(job, missing_job_refuses) {
    const std::string h =
        "{\"chunk_total\":1,\"chunk_index\":0,\"env_sha\":\"a0b1c2d3e4f5\"}";
    FLEET_CHECK(!fleet::job::parseStream(frame(h, "fuel\n")).ok);
}

FLEET_CASE(job, chunk_total_below_one_refuses) {
    const std::string h =
        "{\"job\":\"a\",\"chunk_total\":0,\"chunk_index\":0,"
        "\"env_sha\":\"a0b1c2d3e4f5\"}";
    const fleet::job::Parsed p = fleet::job::parseStream(frame(h, "fuel\n"));
    FLEET_CHECK(!p.ok);
    FLEET_CHECK(p.exit_class == fleet::job::ExitClass::kInputInvalid);
}

FLEET_CASE(job, chunk_index_not_below_total_refuses) {
    const std::string h =
        "{\"job\":\"a\",\"chunk_total\":2,\"chunk_index\":2,"
        "\"env_sha\":\"a0b1c2d3e4f5\"}";
    FLEET_CHECK(!fleet::job::parseStream(frame(h, "fuel\n")).ok);
}

FLEET_CASE(job, env_sha_shape_is_enforced) {
    const char* bad[] = {
        "{\"job\":\"a\",\"chunk_total\":1,\"chunk_index\":0,\"env_sha\":\"abc\"}",
        "{\"job\":\"a\",\"chunk_total\":1,\"chunk_index\":0,\"env_sha\":\"A0B1C2D3E4F5\"}",
        "{\"job\":\"a\",\"chunk_total\":1,\"chunk_index\":0,\"env_sha\":\"a0b1c2d3e4g5\"}",
    };
    for (const char* h : bad) FLEET_CHECK(!fleet::job::parseStream(frame(h, "fuel\n")).ok);
}

FLEET_CASE(job, empty_or_blank_fuel_refuses) {
    FLEET_CHECK(!fleet::job::parseStream(frame(kGoodHeader, std::string())).ok);
    FLEET_CHECK(!fleet::job::parseStream(frame(kGoodHeader, "  \n\t\n")).ok);
}

FLEET_CASE(job, oversized_header_refuses) {
    const std::string h = std::string("{\"job\":\"") + std::string(5000, 'x') +
                          "\",\"chunk_total\":1,\"chunk_index\":0,"
                          "\"env_sha\":\"a0b1c2d3e4f5\"}";
    const fleet::job::Parsed p = fleet::job::parseStream(frame(h, "fuel\n"));
    FLEET_CHECK(!p.ok);
}

FLEET_CASE(job, fuel_is_byte_exact_including_nul_and_markers) {
    const std::string fuel = "a" + mk({0x00}) + "b" + markerRun() + "c\n";
    const fleet::job::Parsed p = fleet::job::parseStream(frame(kGoodHeader, fuel));
    FLEET_CHECK(p.ok);
    FLEET_CHECK(p.fuel == fuel);
    FLEET_CHECK_EQ(p.fuel.size(), fuel.size());
}

FLEET_CASE(job, refusal_text_never_carries_fuel_bytes) {
    // A caller-supplied "job" label can itself carry marker-shaped text, and a
    // refusal must not print it.
    const std::string evil = "evil" + markerRun();
    const std::string h = "{\"job\":\"" + evil + "\"}";
    const fleet::job::Parsed p = fleet::job::parseStream(frame(h, "some fuel\n"));
    FLEET_CHECK(!p.ok);
    FLEET_CHECK(p.reason.find(markerRun()) == std::string::npos);
    FLEET_CHECK(p.reason.find("evil") == std::string::npos);
    FLEET_CHECK(p.reason.find("some fuel") == std::string::npos);
}

FLEET_CASE(job, crlf_header_padding_is_absorbed_fuel_starts_clean) {
    // Measured behavior, not an assumption: CR is JSON whitespace, so a spawner
    // that emits CRLF has its CR absorbed into the header line, and the fuel
    // still begins exactly at the LF boundary.
    const fleet::job::Parsed p =
        fleet::job::parseStream(std::string(kGoodHeader) + "\r\n" + "fuel\n");
    FLEET_CHECK(p.ok);
    FLEET_CHECK(p.fuel == "fuel\n");
}

FLEET_CASE(job, exit_class_names_are_the_ruled_words) {
    FLEET_CHECK_EQ(std::string(fleet::job::className(fleet::job::ExitClass::kAcceptedAll)),
                   std::string("accepted-all"));
    FLEET_CHECK_EQ(std::string(fleet::job::className(fleet::job::ExitClass::kInternalError)),
                   std::string("internal-error"));
    FLEET_CHECK_EQ(std::string(fleet::job::className(fleet::job::ExitClass::kInputInvalid)),
                   std::string("input-invalid"));
    FLEET_CHECK_EQ(std::string(fleet::job::className(fleet::job::ExitClass::kTransportDown)),
                   std::string("transport-down"));
}

FLEET_CASE(job, honesty_codes_map_to_ruled_classes) {
    using fleet::job::ExitClass;
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::Ok)),
                   static_cast<int>(ExitClass::kAcceptedAll));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::BadArgs)),
                   static_cast<int>(ExitClass::kInputInvalid));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::StoreRejected)),
                   static_cast<int>(ExitClass::kInputInvalid));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::LintFail)),
                   static_cast<int>(ExitClass::kInputInvalid));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::QueueFull)),
                   static_cast<int>(ExitClass::kTransportDown));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::Timeout)),
                   static_cast<int>(ExitClass::kTransportDown));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::HostUnreachable)),
                   static_cast<int>(ExitClass::kTransportDown));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::Internal)),
                   static_cast<int>(ExitClass::kInternalError));
    FLEET_CHECK_EQ(static_cast<int>(fleet::job::exitClassFor(fleet::Code::AuthFailed)),
                   static_cast<int>(ExitClass::kInternalError));
}

FLEET_CASE(ingest, fuel_envelope_carries_kind_actor_payload_only) {
    fleet::ingest::Payload p;
    p.text = "the pump failed at 03:12";
    std::string body;
    const fleet::Result r = fleet::ingest::buildFuel("extract", p, body);
    FLEET_CHECK(r.ok());
    const std::optional<fleet::Json> j = fleet::Json::parse(body);
    FLEET_CHECK(j.has_value());
    FLEET_CHECK(j->is_object());
    FLEET_CHECK(*j->find("kind")->as_string().c_str() == 'f');
    FLEET_CHECK(j->find("kind")->as_string() == "fuel");
    FLEET_CHECK(j->find("actor")->as_string() == "extract");
    FLEET_CHECK(j->find("payload")->is_object());
    FLEET_CHECK(j->find("payload")->find("text")->as_string() == "the pump failed at 03:12");
    // memoryd stamps ts; we must not pre-empt it.
    FLEET_CHECK(body.find("\"ts\"") == std::string::npos);
}

FLEET_CASE(ingest, optional_fields_appear_only_when_set) {
    fleet::ingest::Payload p;
    p.text = "text";
    std::string body;
    FLEET_CHECK(fleet::ingest::buildFuel("extract", p, body).ok());
    FLEET_CHECK(body.find("\"sha\"") == std::string::npos);
    FLEET_CHECK(body.find("\"session\"") == std::string::npos);

    p.sha = "a0b1c2d3e4f5";
    p.session = "sess-2026-12-02";
    FLEET_CHECK(fleet::ingest::buildFuel("extract", p, body).ok());
    const std::optional<fleet::Json> j = fleet::Json::parse(body);
    FLEET_CHECK(j.has_value());
    FLEET_CHECK(j->find("payload")->find("sha")->as_string() == "a0b1c2d3e4f5");
    FLEET_CHECK(j->find("payload")->find("session")->as_string() == "sess-2026-12-02");
}

FLEET_CASE(ingest, bad_sha_shape_rejects) {
    fleet::ingest::Payload p;
    p.text = "t";
    p.sha = "A0B1C2D3E4F5";
    std::string body;
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", p, body).ok());
    FLEET_CHECK_EQ(body, std::string());
    p.sha = "abc";
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", p, body).ok());
}

FLEET_CASE(ingest, blank_text_rejects) {
    fleet::ingest::Payload p;
    p.text = "   \n\t ";
    std::string body = "sentinel";
    const fleet::Result r = fleet::ingest::buildFuel("extract", p, body);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK_EQ(body, std::string());
    FLEET_CHECK(!r.hint.empty());  // every refusal ships a next step
}

FLEET_CASE(ingest, actor_label_grammar_enforced) {
    std::string body;
    FLEET_CHECK(!fleet::ingest::buildFuel("ext ract", pay("t"), body).ok());
    FLEET_CHECK(!fleet::ingest::buildFuel(std::string(), pay("t"), body).ok());
    FLEET_CHECK(fleet::ingest::labelOk("extract"));
    FLEET_CHECK(!fleet::ingest::labelOk(""));
    FLEET_CHECK(!fleet::ingest::labelOk(std::string("a") + mk({0x01})));
}

FLEET_CASE(ingest, builder_is_kind_agnostic) {
    // The kind-opening pack is another lane's file; whatever kind the lead
    // settles on, this builder must produce the same envelope shape.
    std::string a;
    std::string b;
    FLEET_CHECK(fleet::ingest::build("fuel", "extract", pay("t"), a).ok());
    FLEET_CHECK(fleet::ingest::build("session_delta", "extract", pay("t"), b).ok());
    FLEET_CHECK(a != b);
    FLEET_CHECK(b.find("session_delta") != std::string::npos);
}

FLEET_CASE(ingest, over_line_bound_refuses_before_any_send) {
    fleet::ingest::Payload p;
    p.text = std::string(70000, 'q');
    std::string body = "sentinel";
    const fleet::Result r = fleet::ingest::buildFuel("extract", p, body);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK_EQ(body, std::string());
    FLEET_CHECK(r.message.find("65536") != std::string::npos);
}

FLEET_CASE(ingest, refusal_never_leaks_payload_text) {
    const std::string secret = "quote" + markerRun() + "end";
    fleet::ingest::Payload p;
    p.text = secret;
    p.sha = "nothex";
    std::string body;
    const fleet::Result r = fleet::ingest::buildFuel("extract", p, body);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK(r.message.find(secret) == std::string::npos);
    FLEET_CHECK(r.message.find(markerRun()) == std::string::npos);
    FLEET_CHECK_EQ(body, std::string());
}

FLEET_CASE(ingest, vertical_tabs_and_form_feeds_are_not_content) {
    // The FAIL-OPEN this file exists to close: the builder used to count VT (0x0b) and
    // form feed (0x0c) as content while memoryd calls such a text blank
    // (memoryd_svc.cpp:1977 and :2033 test the six bytes space/TAB/LF/CR/VT/FF).
    // A pusher that emits only control bytes was accepted here and refused at the queue.
    std::string body = "sentinel";
    const fleet::Result r = fleet::ingest::buildFuel("extract", pay(mk({11, 12, 32, 9})), body);
    FLEET_CHECK(!r.ok());
    FLEET_CHECK_EQ(body, std::string());
    FLEET_CHECK(!r.hint.empty());
    // the counterpart half: the same bytes plus one real character ARE content, on both
    // sides of the wire — so the fix moved the boundary, it did not forbid the text.
    FLEET_CHECK(fleet::ingest::buildFuel("extract", pay(mk({11, 12, 32, 9}) + "x",
                                             "", ""), body).ok());
    FLEET_CHECK(!body.empty());
}

FLEET_CASE(ingest, session_labels_obey_the_grammar_before_anything_is_sent) {
    // payload.session is optional, but a session that IS sent is a LABEL: the landed
    // validator runs label_law on it (memoryd_svc.cpp:1998 and :2056), the same grammar
    // it runs on actor. The builder checked actor and not session - a CR, a space, or an
    // empty-looking label was accepted here and refused after a round trip.
    std::string body;
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "", "two words"), body).ok());
    FLEET_CHECK_EQ(body, std::string());
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "", mk({0x0d})), body).ok());
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "", mk({0x00})), body).ok());
    // the label the queue itself accepts, accepted here
    FLEET_CHECK(fleet::ingest::buildFuel("extract", pay("t", "a0b1c2d3e4f5",
                                                        "sess-2026-12-03"), body).ok());
    FLEET_CHECK(!body.empty());
    // and the omission is still just an omission: no session key is written
    std::string plain;
    FLEET_CHECK(fleet::ingest::buildFuel("extract", pay("t"), plain).ok());
    FLEET_CHECK(plain.find("\"session\"") == std::string::npos);
}

FLEET_CASE(ingest, labelOk_refuses_every_blank_and_control_label) {
    // (3) of the fuel-envelope audit: labelOk is NOT satisfiable by a label that is
    // blank once trimmed, nor by one carrying CR or NUL. Every byte below 0x21 is out,
    // so a trim-only label ("  \t\r\n\v\f") is refused on its first byte, and the
    // printable band's two edges are accepted - the boundary is 0x21 and 0x7e.
    FLEET_CHECK(!fleet::ingest::labelOk(""));
    FLEET_CHECK(!fleet::ingest::labelOk(" "));
    FLEET_CHECK(!fleet::ingest::labelOk(std::string(" \t\r\n") + mk({11, 12})));
    FLEET_CHECK(!fleet::ingest::labelOk(std::string(1, '\r')));
    FLEET_CHECK(!fleet::ingest::labelOk(std::string(1, '\0')));
    FLEET_CHECK(!fleet::ingest::labelOk(std::string(1, '\x7f')));  // DEL: not printable
    FLEET_CHECK(!fleet::ingest::labelOk("a" + mk({0x80})));         // non-ASCII
    FLEET_CHECK(fleet::ingest::labelOk("extract"));
    FLEET_CHECK(fleet::ingest::labelOk("!"));
    FLEET_CHECK(fleet::ingest::labelOk(std::string(1, '~')));  // 0x7e, the upper edge
}

FLEET_CASE(ingest, sha_shape_is_length_and_lowercase_hex_and_nothing_else) {
    std::string body;
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "A0B1C2D3E4F5"), body).ok());
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "a0b1c2d3e4f"), body).ok());
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "a0b1c2d3e4f55"), body).ok());
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "a0b1c2 d3e4f5"), body).ok());
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", "a0b1c2d3e4f\n"), body).ok());
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay("t", mk({0x0b}) + "0b1c2d3e4f55"), body).ok());
    FLEET_CHECK_EQ(body, std::string());
    // Well-shaped but NOT a digest of this text: nothing here can tell, and nothing in
    // the landed code claims to - the queue compares the sha STRING (queue_.has_payload_string
    // at memoryd_svc.cpp:2013 and :2066), it never re-hashes the payload. So the claim
    // "the builder rejects a sha whose payload does not match" is false of this code; what
    // it does guarantee is the shape, which is what a retry-matching key needs.
    FLEET_CHECK(fleet::ingest::buildFuel("extract", pay("unrelated text",
                                                        "000000000000"), body).ok());
    FLEET_CHECK(body.find("000000000000") != std::string::npos);
}

FLEET_CASE(ingest, the_text_bound_is_the_queues_not_the_builders) {
    // (2) of the audit: a text between schema.max_text_bytes (store.hpp:76, 16384) and
    // this file's line bound is NOT caught here - this builder is kind-agnostic by ruling,
    // so the per-kind text law stays with its one authority (memoryd_svc.cpp:1990 for
    // session_delta, :2043 for fuel, each naming the number it measured). What is pinned
    // is that the builder does not invent a second bound and does not write anything, and
    // that its own bound still bounds what it emits.
    std::string body;
    FLEET_CHECK(fleet::ingest::buildFuel("extract", pay(std::string(17 * 1024, 'x')), body).ok());
    FLEET_CHECK(body.size() >= 17u * 1024u);
    FLEET_CHECK(body.size() < fleet::ingest::kMaxEnvelopeBytes);
    std::string too_big;
    FLEET_CHECK(!fleet::ingest::buildFuel("extract", pay(std::string(70000, 'x')), too_big).ok());
    FLEET_CHECK_EQ(too_big, std::string());
}

FLEET_CASE(ingest, envelope_survives_jsonl_round_trip) {
    fleet::ingest::Payload p;
    p.text = "multi\nline\ttext with \"quotes\" and unicode-safe bytes\n";
    std::string body;
    FLEET_CHECK(fleet::ingest::buildFuel("extract", p, body).ok());
    FLEET_CHECK(body.find('\n') == std::string::npos);  // one envelope, one line
    const std::optional<fleet::Json> j = fleet::Json::parse(body);
    FLEET_CHECK(j.has_value());
    FLEET_CHECK(j->find("payload")->find("text")->as_string() == p.text);
}
