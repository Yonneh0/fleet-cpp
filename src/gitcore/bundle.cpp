// src/gitcore/bundle.cpp — the bundle format of gitcore: the text frame in
// front of a pack, and nothing behind it. The pack is the caller's and this
// file's business ends where the pack begins: bundleWrite carries the bytes
// it is handed after the frame, bundleParse hands back everything after the
// blank line as the pack, and neither checks what the pack holds — that is
// the pack layer's contract (packfile.h) and the receiving road's job
// (receive.h). What this file stands is the frame git itself states: the
// header line, the ref lines, the blank line, and the refusals that name the
// line a bundle broke on.
#include "gitcore/bundle.h"

#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "gitcore/objects.h"
#include "gitcore/refs.h"

namespace ols {
namespace gitcore {
namespace {
// The next line of the text section, newline taken off; false when
// the bytes end. carriage says the line ended in '\r' before its
// newline: git's bundles end lines in a newline only, and a
// carriage return is a fact about the bundle, not something to
// trim away.
bool nextLine(const std::string& bytes, std::size_t& pos, std::string& line, bool& carriage) {
  if (pos >= bytes.size())
    return false;
  const std::size_t nl = bytes.find('\n', pos);
  if (nl == std::string::npos) {
    line = bytes.substr(pos);
    pos = bytes.size();
    carriage = false;
    return true;
  }
  line = bytes.substr(pos, nl - pos);
  pos = nl + 1;
  carriage = !line.empty() && line.back() == '\r';
  if (carriage)
    line.pop_back();
  return true;
}

// The version a header line states: 1 or 2 for the versions this
// layer reads, 0 when the line is not a "# vN git bundle" header
// at all, and the negated number when it is a header of a version
// that is not one of those two — so the refusal can name the
// version it refused.
int headerVersion(const std::string& line) {
  if (line.rfind("# v", 0) != 0)
    return 0;
  // The space that ends the version word: the first space after
  // "# v", not the one right after the hash.
  const std::size_t sp = line.find(' ', 3);
  if (sp == std::string::npos || sp < 4)
    return 0;
  const std::string word = line.substr(3, sp - 3);
  if (word.size() != 1 || word[0] < '0' || word[0] > '9')
    return 0;
  const int v = word[0] - '0';
  return (v == 1 || v == 2) ? v : -v;
}
} // namespace

bool bundleWrite(const std::vector<BundleRef>& refs, const std::vector<std::uint8_t>& pack,
                 std::string& out, std::string& error) {
  out.clear();
  if (refs.empty()) {
    error = "a bundle that carries no ref carries no move, and this layer does not "
            "write one";
    return false;
  }
  std::set<std::string> seen;
  std::vector<BundleRef> stated;
  for (const BundleRef& r : refs) {
    if (!isValidRefName(r.name)) {
      error = "the bundle names a ref this layer refuses: " + r.name;
      return false;
    }
    ObjectId id;
    if (!ObjectId::parse(r.oid, id) || !id.valid()) {
      error = "the bundle names an id for " + r.name + " that is not one: " + r.oid;
      return false;
    }
    if (!seen.insert(r.name).second) {
      error = "the bundle names the ref " + r.name + " twice";
      return false;
    }
    BundleRef row;
    row.name = r.name;
    row.oid = id.to_hex(); // the id as this layer spells it: lowered
    stated.push_back(std::move(row));
  }
  out = "# v1 git bundle\n";
  for (const BundleRef& r : stated)
    out += r.name + " " + r.oid + "\n";
  out += "\n";
  out.append(reinterpret_cast<const char*>(pack.data()), pack.size());
  return true;
}

bool bundleParse(const std::string& bytes, std::vector<BundleRef>& refs,
                 std::vector<std::uint8_t>& pack, std::string& error) {
  refs.clear();
  pack.clear();
  std::size_t pos = 0;
  std::string line;
  bool carriage = false;
  std::size_t lineno = 0;

  if (!nextLine(bytes, pos, line, carriage)) {
    error = "the bytes carry no line, and a bundle opens with its header line";
    return false;
  }
  ++lineno;
  const int version = headerVersion(line);
  if (version == 0) {
    error = "the bytes do not open with a bundle header: the first line is \"" + line + "\"";
    return false;
  }
  if (version < 0) {
    error =
        "a bundle of version " + std::to_string(-version) + " is not a version this layer reads";
    return false;
  }

  // v2 states its prerequisites between the header and the refs; the
  // importing store checks what it holds for itself, so they are
  // read, checked as ids, and dropped.
  if (version == 2) {
    for (;;) {
      if (!nextLine(bytes, pos, line, carriage)) {
        error = "the bundle ends inside its prerequisite section";
        return false;
      }
      ++lineno;
      if (carriage) {
        error = "the bundle's line " + std::to_string(lineno) +
                " ends in a carriage return, and git's bundles end lines in a "
                "newline";
        return false;
      }
      if (line.empty())
        break;
      ObjectId pre;
      if (!ObjectId::parse(line, pre) || !pre.valid()) {
        error = "the bundle's prerequisite on line " + std::to_string(lineno) +
                " is not an id: " + line;
        return false;
      }
    }
  }

  std::set<std::string> seen;
  for (;;) {
    if (!nextLine(bytes, pos, line, carriage)) {
      error = "the bundle carries no blank line where the pack should begin";
      return false;
    }
    ++lineno;
    if (carriage) {
      error = "the bundle's line " + std::to_string(lineno) +
              " ends in a carriage return, and git's bundles end lines in a newline";
      return false;
    }
    if (line.empty())
      break;
    const std::size_t sp = line.find(' ');
    if (sp == std::string::npos || sp + 1 >= line.size() ||
        line.find(' ', sp + 1) != std::string::npos) {
      error = "the bundle's line " + std::to_string(lineno) + " is not a name and an id: " + line;
      return false;
    }
    const std::string name = line.substr(0, sp);
    const std::string oid = line.substr(sp + 1);
    if (!isValidRefName(name)) {
      error = "the bundle names a ref this layer refuses: " + name;
      return false;
    }
    ObjectId id;
    if (!ObjectId::parse(oid, id) || !id.valid()) {
      error = "the bundle names an id for " + name + " that is not one: " + oid;
      return false;
    }
    if (!seen.insert(name).second) {
      error = "the bundle names the ref " + name + " twice";
      return false;
    }
    BundleRef row;
    row.name = name;
    row.oid = id.to_hex();
    refs.push_back(std::move(row));
  }

  pack.resize(bytes.size() - pos);
  for (std::size_t i = pos; i < bytes.size(); ++i)
    pack[i - pos] = static_cast<std::uint8_t>(bytes[i]);
  return true;
}

} // namespace gitcore
} // namespace ols