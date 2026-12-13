// src/gitcore/objectstore.cpp — the pack fallthrough every door walks, once.
//
// Moved verbatim in substance from the studio's own reader (the phase-D1h
// reader in servers/projectsvc.cpp) so the upload-pack door reads what the
// history doors read: loose first, then every pack of the objects directory,
// the set cached per directory and re-listed on every miss.
#include "objectstore.h"

#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <vector>

#include "gitcore/packfile.h"

namespace ols::gitcore {
namespace {

namespace fs = std::filesystem;

struct PackSet {
  std::vector<std::unique_ptr<Packfile>> packs;
  std::set<std::string> opened; // idx paths already opened, across misses
};

std::mutex g_pack_mu;
std::map<std::string, PackSet> g_pack_cache; // objects dir -> pack set

bool read_pack_pair(const fs::path& idx_path, std::vector<std::uint8_t>& idx_bytes,
                    std::vector<std::uint8_t>& pack_bytes) {
  std::ifstream in(idx_path, std::ios::binary);
  if (!in) {
    return false;
  }
  idx_bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  fs::path pack_path = idx_path;
  pack_path.replace_extension(".pack");
  std::ifstream pin(pack_path, std::ios::binary);
  if (!pin) {
    return false;
  }
  pack_bytes.assign(std::istreambuf_iterator<char>(pin), std::istreambuf_iterator<char>());
  return true;
}

ObjectKind kind_from_pack_name(const std::string& name) {
  if (name == "commit") {
    return ObjectKind::Commit;
  }
  if (name == "tree") {
    return ObjectKind::Tree;
  }
  if (name == "tag") {
    return ObjectKind::Tag;
  }
  return ObjectKind::Blob;
}

void refresh_pack_set(const std::string& objects_dir, PackSet& set, std::string& why) {
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(objects_dir + "/pack", ec)) {
    if (ec) {
      break;
    }
    if (!e.is_regular_file()) {
      continue;
    }
    const std::string name = e.path().filename().string();
    if (name.size() < 5 || name.compare(name.size() - 4, 4, ".idx") != 0) {
      continue;
    }
    const std::string idx_path = e.path().string();
    if (set.opened.count(idx_path)) {
      continue;
    }
    std::vector<std::uint8_t> idx_bytes, pack_bytes;
    std::string open_err;
    if (!read_pack_pair(e.path(), idx_bytes, pack_bytes)) {
      why = "the pack pair at " + idx_path + " would not read";
      continue;
    }
    auto pf = std::make_unique<Packfile>();
    if (!pf->open(pack_bytes, idx_bytes, open_err)) {
      why = "the pack at " + idx_path + " does not open: " + open_err;
      continue; // a pack that lies is skipped, never cached as truth
    }
    set.opened.insert(idx_path);
    set.packs.push_back(std::move(pf));
  }
}

} // namespace

bool readObjectAny(const std::string& objects_dir, const ObjectId& id, LooseObject& out,
                   std::string& why) {
  if (looseObjectReadAt(objects_dir, id, out, why)) {
    return true;
  }
  const std::string loose_why = why;
  std::lock_guard<std::mutex> lk(g_pack_mu);
  PackSet& set = g_pack_cache[objects_dir];
  std::string refresh_why;
  refresh_pack_set(objects_dir, set, refresh_why);
  for (const auto& pf : set.packs) {
    PackObject po;
    std::string lerr;
    if (!pf->lookup(id, po, lerr)) {
      continue;
    }
    std::vector<std::uint8_t> raw;
    std::string rerr;
    if (!pf->resolveOid(id, raw, rerr)) {
      continue;
    }
    // raw is git's framing: "type size NUL content"
    std::size_t nul = std::string::npos;
    for (std::size_t i = 0; i < raw.size(); ++i) {
      if (raw[i] == 0) {
        nul = i;
        break;
      }
    }
    if (nul == std::string::npos) {
      continue;
    }
    const std::string header(reinterpret_cast<const char*>(raw.data()), nul);
    const std::size_t sp = header.find(' ');
    if (sp == std::string::npos) {
      continue;
    }
    out.kind = kind_from_pack_name(header.substr(0, sp));
    out.content.assign(raw.begin() + static_cast<std::ptrdiff_t>(nul) + 1, raw.end());
    return true;
  }
  why = "the object stands neither loose nor in any pack of " + objects_dir +
        " (loose said: " + loose_why + ")";
  if (!refresh_why.empty()) {
    why += "; the pack road said: " + refresh_why;
  }
  return false;
}

} // namespace ols::gitcore