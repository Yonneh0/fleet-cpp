// src/gitcore/sendpack_wire.cpp — the client half of the push wire: the
// command section and the delta set behind it. The server half answers in
// serve_receive.cpp and receive.cpp; the bytes named in receive.cpp:1017 are
// the ones written here, and the object walk rides objectstore.h's one read.
#include "gitcore/sendpack_wire.h"

#include <set>

#include "gitcore/objects.h"
#include "gitcore/objectstore.h"
#include "gitcore/wire.h"

namespace ols {
namespace gitcore {

bool sendPackCommandSection(const std::vector<SendPackMove>& moves, std::vector<std::uint8_t>& out,
                            std::string& error) {
  if (moves.empty()) {
    error = "the command section carries no move: a flush-only section is "
            "the shape serve_receive.cpp answers with no commands to "
            "answer";
    return false;
  }
  bool first = true;
  for (const SendPackMove& m : moves) {
    // git states a creation's old value as the null sha, forty zeros: the
    // oracle's receive-pack refused an empty old id ("expected old/new/ref").
    // An empty old id is our caller's way of saying the remote holds nothing;
    // the wire states it the way git states it.
    const std::string old = m.old_id.empty() ? std::string(40, '0') : m.old_id;
    std::string line = old + " " + m.new_id + " " + m.name;
    if (first) {
      // The client's capabilities ride on the FIRST command line after a NUL,
      // the shape the oracle's trace showed and our own receive side reads
      // (receive.cpp:1005-1011). report-status is what makes the answer a
      // report; a stream without it drew a capability echo instead.
      line += std::string(1, '\0') + " report-status";
      first = false;
    }
    if (!pktWrite(line, out, error)) {
      return false;
    }
  }
  pktFlush(out);
  return true;
}

namespace {

RecordKind recordOf(ObjectKind kind) {
  switch (kind) {
  case ObjectKind::Commit:
    return RecordKind::Commit;
  case ObjectKind::Tree:
    return RecordKind::Tree;
  case ObjectKind::Tag:
    return RecordKind::Tag;
  case ObjectKind::Blob:
    break;
  }
  return RecordKind::Blob;
}

// The delta walk. Both directions share one reader and one refusal voice:
// an id that does not parse, an object neither road holds, and a tree or
// commit that does not stand are all false with the reason named.
struct DeltaWalk {
  const std::string& objects_dir;
  std::set<std::string> seen;
  // The closure the remote already holds, when one stands: a gather walk
  // stops at its edges instead of re-sending what the remote has.
  const std::set<std::string>* skip{nullptr};
  // excluding true: record nothing, mark the closure. excluding false:
  // record what the seen set has not met.
  bool walk(const std::string& oid_hex, bool excluding, std::vector<LooseForPack>& out,
            std::string& error) {
    if (!excluding && skip != nullptr && skip->count(oid_hex) != 0) {
      return true;
    }
    if (!seen.insert(oid_hex).second) {
      return true;
    }
    ObjectId id;
    if (!ObjectId::parse(oid_hex, id)) {
      error = "a delta tip is not an id this layer reads: " + oid_hex;
      return false;
    }
    LooseObject lo;
    std::string why;
    if (!readObjectAny(objects_dir, id, lo, why)) {
      error = "the delta walk meets an object neither road holds: " + oid_hex + " — " + why;
      return false;
    }
    if (!excluding) {
      LooseForPack packed;
      packed.kind = recordOf(lo.kind);
      packed.content.assign(lo.content.begin(), lo.content.end());
      out.push_back(std::move(packed));
    }
    std::string parse_error;
    if (lo.kind == ObjectKind::Commit) {
      CommitObject co;
      if (!commitParse(lo.content, co, parse_error)) {
        error =
            "the delta walk meets a commit that does not stand: " + oid_hex + " — " + parse_error;
        return false;
      }
      if (!walk(co.tree.to_hex(), excluding, out, error)) {
        return false;
      }
      for (const ObjectId& parent : co.parents) {
        if (!walk(parent.to_hex(), excluding, out, error)) {
          return false;
        }
      }
      return true;
    }
    if (lo.kind == ObjectKind::Tree) {
      TreeObject to;
      if (!treeParse(lo.content, to, parse_error)) {
        error = "the delta walk meets a tree that does not stand: " + oid_hex + " — " + parse_error;
        return false;
      }
      for (const TreeEntry& entry : to.entries) {
        if (!walk(entry.id.to_hex(), excluding, out, error)) {
          return false;
        }
      }
      return true;
    }
    if (lo.kind == ObjectKind::Tag) {
      TagObject tg;
      if (!tagParse(lo.content, tg, parse_error)) {
        error = "the delta walk meets a tag that does not stand: " + oid_hex + " — " + parse_error;
        return false;
      }
      return walk(tg.target.to_hex(), excluding, out, error);
    }
    return true; // a blob stands on its own bytes
  }
};

} // namespace

bool sendPackDelta(const std::string& objects_dir, const std::vector<std::string>& new_tips,
                   const std::vector<std::string>& old_tips, std::vector<LooseForPack>& out,
                   std::string& error) {
  DeltaWalk exclude{objects_dir, {}, nullptr};
  for (const std::string& tip : old_tips) {
    if (!exclude.walk(tip, true, out, error)) {
      return false;
    }
  }
  std::set<std::string> held = exclude.seen;
  DeltaWalk gather{objects_dir, {}, &held};
  for (const std::string& tip : new_tips) {
    if (held.count(tip) != 0) {
      continue; // the remote holds this tip whole; nothing to send
    }
    if (!gather.walk(tip, false, out, error)) {
      return false;
    }
  }
  return true;
}

bool sendPackBody(const std::string& objects_dir, const std::vector<SendPackMove>& moves,
                  const std::vector<std::string>& new_tips,
                  const std::vector<std::string>& old_tips, std::vector<std::uint8_t>& out,
                  std::string& error) {
  std::vector<std::uint8_t> section;
  if (!sendPackCommandSection(moves, section, error)) {
    return false;
  }
  std::vector<LooseForPack> delta;
  if (!sendPackDelta(objects_dir, new_tips, old_tips, delta, error)) {
    return false;
  }
  std::vector<std::uint8_t> pack;
  std::vector<IndexEntry> entries;
  if (!writePack(delta, pack, entries)) {
    error = "the delta set does not pack: the writer refused it";
    return false;
  }
  out = std::move(section);
  out.insert(out.end(), pack.begin(), pack.end());
  return true;
}

bool readSendPackReport(const std::uint8_t* bytes, std::size_t count, SendPackReport& out,
                        std::string& error) {
  PktReader reader(bytes, count);
  std::vector<std::string> lines;
  PktKind kind;
  std::string_view payload;
  for (;;) {
    if (!reader.next(kind, payload, error)) {
      break; // exhaust or malformed: what stands is what stands
    }
    if (kind == PktKind::Flush) {
      break;
    }
    if (kind != PktKind::Data) {
      error = "the answer carries a packet that is neither data nor flush";
      return false;
    }
    // git's report lines end in a newline inside the pkt; the state word is
    // what stands before it.
    std::string line(payload.data(), payload.size());
    if (!line.empty() && line.back() == '\n') {
      line.pop_back();
    }
    lines.push_back(std::move(line));
  }
  if (lines.empty()) {
    error = "the answer carries no line at all";
    return false;
  }
  const std::string& first = lines.front();
  if (first.rfind("unpack ", 0) != 0) {
    error = "the answer opens with a line that is not the unpack line: " + first;
    return false;
  }
  const std::string unpack_rest = first.substr(std::string("unpack ").size());
  if (unpack_rest == "ok") {
    out.unpack_ok = true;
  } else if (unpack_rest.rfind("ng ", 0) == 0) {
    out.unpack_ok = false;
    out.unpack_reason = unpack_rest.substr(3);
  } else {
    error = "the unpack line carries neither ok nor an ng reason: " + first;
    return false;
  }
  // git's report-status puts the state first: "ok <ref>" or "ng <ref> <reason>".
  // The oracle's trace showed that order; our own writer stands in it too
  // (receive.cpp's reportStatus), so one shape serves both sides.
  for (std::size_t i = 1; i < lines.size(); ++i) {
    const std::string& line = lines[i];
    if (line.rfind("ok ", 0) == 0) {
      out.refs.emplace_back(line.substr(3), std::string("ok"));
      continue;
    }
    if (line.rfind("ng ", 0) == 0) {
      const std::string rest = line.substr(3);
      const std::size_t sp = rest.find(' ');
      if (sp == std::string::npos || sp == 0) {
        error = "an ng line carries no ref or no reason: " + line;
        return false;
      }
      out.refs.emplace_back(rest.substr(0, sp), "ng " + rest.substr(sp + 1));
      continue;
    }
    error = "a report line carries neither ok nor an ng state: " + line;
    return false;
  }
  return true;
}

} // namespace gitcore
} // namespace ols