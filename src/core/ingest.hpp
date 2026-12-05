#ifndef FLEET_CORE_INGEST_HPP
#define FLEET_CORE_INGEST_HPP

// Ingest envelope builder — kind-agnostic by ruling, payload law READ from the
// landed validator, never invented.
//
// Envelope (memoryd_svc.cpp Service::ingest at af54604): the POST body carries
// {kind, actor, payload}; memoryd stamps ts itself, so nothing here sets it, and
// the payload object is recorded verbatim into the queue entry.
//
// Which kind: lead ruled 2026-12-02 that extraction output posts as the staged
// kind "fuel". The landed code has NO payload law for that kind — the kind
// whitelist (memoryd_svc.cpp:1743) and its staged-vocab refusal (:1749) fire
// before any payload check — so the payload shape follows the session_delta
// analog the lead named:
//   text     required, non-empty, whitespace does not count  (:1797, :1809)
//   sha      optional, 12 lowercase hex                      (:1834)
//   session  optional; when it is sent it obeys the same label grammar as actor
//            (:1826 → label_law, non-empty printable ASCII, no spaces)
// The BLANK set is the validator's own: a text is blank when every byte is one of
// space, tab, LF, CR, VT (11) or form feed (12). Matching it here is what keeps a
// pusher from shipping an envelope the queue then refuses.
// Opening the kind itself (deleting the refusal, plus its tests) is a SEPARATE
// pack that belongs to another lane; this file must keep working for whatever
// kind the lead settles on, which is why the kind is a parameter.
//
// Cap: what is checked HERE is the request body against a COPY of
// schema.max_line_bytes (store.hpp:75, default 65536) — a copy, not the live schema,
// so it is a lower bound: memoryd measures the exact bytes Queue::push would write
// (the envelope carries claim_id and ts, which this file cannot know) against the
// configured value, and that measurement is the authority. A body just under this
// number can therefore still be refused by the queue — refused, never sent-and-
// silently-accepted. schema.max_text_bytes (store.hpp:76, 16384) is NOT mirrored
// here on purpose: it is a per-kind law and this builder is kind-agnostic by ruling,
// so a 16 KiB..64 KiB text passes here and is refused at the queue by name.

#include <string>
#include <string_view>

#include "core/honesty.hpp"

namespace fleet {
namespace ingest {

// schema.max_line_bytes default, per the landed comment; the queue file is
// re-read as JSONL, so one envelope must fit one line.
constexpr std::size_t kMaxEnvelopeBytes = 65536;
constexpr std::size_t kShaHex = 12;

struct Payload {
    std::string text;     // required
    std::string sha;      // optional; empty means absent
    std::string session;  // optional; empty means absent
};

// Build one envelope body. On refusal `body` is cleared and the Result carries
// message + hint (a next step), naming fields and counts only — never payload
// text, which is fuel-shaped (G16).
Result build(std::string_view kind, std::string_view actor, const Payload& payload,
             std::string& body);

// The ruled call site: the "fuel" kind.
Result buildFuel(std::string_view actor, const Payload& payload, std::string& body);

// True when a value satisfies the store's label grammar as the landed
// label_law enforces it: non-empty, printable ASCII, no spaces.
bool labelOk(std::string_view value);

} // namespace ingest
} // namespace fleet

#endif // FLEET_CORE_INGEST_HPP
