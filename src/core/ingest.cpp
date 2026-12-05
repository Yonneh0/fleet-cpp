// Envelope builder — see ingest.hpp for the law traces.

#include "core/ingest.hpp"

#include "core/json.hpp"

#include <utility>
#include <vector>

namespace fleet {
namespace ingest {
namespace {

Result refuse(const std::string& why, const std::string& next_step) {
    return Result::fail(Code::BadArgs, why, next_step);
}

bool hasNonSpace(std::string_view s) {
    // The blank set is READ from the landed validator, not invented here: memoryd_svc.cpp
    // :1977 and :2033 call a text blank when every byte is one of space, tab, LF, CR,
    // VT (11) or form feed (12). The set before this left 11 and 12 out, so "\v\f" was
    // counted as content here and refused at the queue - the fail-open half of a pair
    // this file exists to close.
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != 11 && c != 12) return true;
    }
    return false;
}

bool isHexLower(std::string_view s, std::size_t want) {
    if (s.size() != want) return false;
    for (char ch : s) {
        const unsigned char c = static_cast<unsigned char>(ch);
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
    }
    return true;
}

} // namespace

bool labelOk(std::string_view value) {
    if (value.empty()) return false;
    for (char ch : value) {
        const unsigned char c = static_cast<unsigned char>(ch);
        // Printable ASCII starts at 0x21; 0x20 (space) and everything above
        // 0x7e are excluded, exactly as the landed label_law does.
        if (c < 0x21 || c > 0x7e) return false;
    }
    return true;
}

Result build(std::string_view kind, std::string_view actor, const Payload& payload,
             std::string& body) {
    body.clear();

    if (kind.empty()) {
        return refuse("envelope needs a kind",
                      "kind is the queue discriminator the validator selects on");
    }
    if (!labelOk(kind)) {
        return refuse("envelope kind must be printable ASCII without spaces",
                      "use the landed label grammar; the validator applies the same law");
    }
    if (!labelOk(actor)) {
        return refuse("envelope actor must be a non-empty printable ASCII label "
                      "without spaces",
                      "name the producing component (ruled value for this lane: extract)");
    }
    if (payload.text.empty() || !hasNonSpace(payload.text)) {
        return refuse("payload.text is empty",
                      "the text itself; whitespace does not count as content");
    }
    if (!payload.sha.empty() && !isHexLower(payload.sha, kShaHex)) {
        return refuse("payload.sha must be 12 lowercase hex digits",
                      "hash the source environment and pass the first 12 hex digits");
    }
    // session is optional, but a session that IS sent obeys the store's label grammar:
    // the landed validator applies label_law to payload.session at memoryd_svc.cpp:1998
    // and :2056, exactly as it does to actor. Accepting "two words" here and letting the
    // queue refuse it is the same fail-open the text and sha checks above already closed.
    if (!payload.session.empty() && !labelOk(payload.session)) {
        return refuse("payload.session must be a printable ASCII label without spaces",
                      "an opaque session label obeying the same grammar as actor");
    }

    std::vector<Json::Pair> pay;
    pay.emplace_back(Json::Pair{"text", Json::make_string(payload.text)});
    if (!payload.sha.empty()) {
        pay.emplace_back(Json::Pair{"sha", Json::make_string(payload.sha)});
    }
    if (!payload.session.empty()) {
        pay.emplace_back(Json::Pair{"session", Json::make_string(payload.session)});
    }

    std::vector<Json::Pair> top;
    top.emplace_back(Json::Pair{"kind", Json::make_string(std::string(kind))});
    top.emplace_back(Json::Pair{"actor", Json::make_string(std::string(actor))});
    top.emplace_back(Json::Pair{"payload", Json::make_object(std::move(pay))});

    body = Json::make_object(std::move(top)).dump();

    // Measured against the same bound the validator measures, before anything
    // is sent: the queue file is re-read as JSONL, so the envelope plus its
    // line break has to fit.
    if (body.size() + 1 > kMaxEnvelopeBytes) {
        const std::string n = std::to_string(body.size());
        const std::string cap = std::to_string(kMaxEnvelopeBytes);
        body.clear();
        return refuse("envelope would be " + n + " bytes, over the " + cap +
                          "-byte line bound",
                      "split the payload into several envelopes");
    }
    return Result::success();
}

Result buildFuel(std::string_view actor, const Payload& payload, std::string& body) {
    return build("fuel", actor, payload, body);
}

} // namespace ingest
} // namespace fleet
