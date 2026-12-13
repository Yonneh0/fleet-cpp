// src/gitcore/zip_store.cpp — the store-only zip container. See the header
// for the law this file stands by: false plus a reason, never a throw.
#include "gitcore/zip_store.hpp"

#include <cstring>

namespace ols {
namespace gitcore {
namespace {

// CRC-32, the zip standard: reflected polynomial 0xEDB88320, init and final
// invert as the format states. Table built once at first use.
const std::uint32_t* crc_table() {
  static std::uint32_t table[256];
  static bool built = false;
  if (!built) {
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k)
        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
      table[i] = c;
    }
    built = true;
  }
  return table;
}

std::uint32_t crc32_of(const std::uint8_t* p, std::size_t n) {
  const std::uint32_t* t = crc_table();
  std::uint32_t c = 0xFFFFFFFFu;
  for (std::size_t i = 0; i < n; ++i)
    c = t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

void put16(std::string& s, std::uint32_t v) {
  s.push_back(static_cast<char>(v & 0xFF));
  s.push_back(static_cast<char>((v >> 8) & 0xFF));
}

void put32(std::string& s, std::uint64_t v) {
  s.push_back(static_cast<char>(v & 0xFF));
  s.push_back(static_cast<char>((v >> 8) & 0xFF));
  s.push_back(static_cast<char>((v >> 16) & 0xFF));
  s.push_back(static_cast<char>((v >> 24) & 0xFF));
}

std::uint32_t get16(const char* p) {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(p[0])) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(p[1])) << 8);
}

std::uint32_t get32(const char* p) {
  return get16(p) | (static_cast<std::uint32_t>(get16(p + 2)) << 16);
}

bool name_refused(const std::string& n, std::string& error) {
  if (n.empty()) {
    error = "zip: a member name cannot be empty";
    return true;
  }
  if (n.find('\0') != std::string::npos) {
    error = "zip: a member name cannot carry a NUL";
    return true;
  }
  if (n.find('\\') != std::string::npos) {
    error = "zip: a member name carries a backslash, which is not a separator here";
    return true;
  }
  if (n[0] == '/') {
    error = "zip: a member name cannot lead with a slash";
    return true;
  }
  std::size_t seg_start = 0;
  while (seg_start <= n.size()) {
    const std::size_t seg_end = n.find('/', seg_start);
    const std::size_t seg_len = (seg_end == std::string::npos ? n.size() : seg_end) - seg_start;
    if (seg_len == 2 && n[seg_start] == '.' && n[seg_start + 1] == '.') {
      error = "zip: a member name cannot carry a .. segment";
      return true;
    }
    if (seg_end == std::string::npos)
      break;
    seg_start = seg_end + 1;
  }
  return false;
}

} // namespace

bool zipWrite(const std::vector<ZipEntry>& entries, std::string& out, std::string& error) {
  out.clear();
  error.clear();
  std::vector<std::uint64_t> offsets(entries.size(), 0);
  std::uint64_t offset = 0;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    if (name_refused(entries[i].name, error))
      return false;
    for (std::size_t j = 0; j < i; ++j) {
      if (entries[j].name == entries[i].name) {
        error = "zip: the name \"" + entries[i].name + "\" stands twice";
        return false;
      }
    }
    const std::uint32_t crc = crc32_of(entries[i].bytes.data(), entries[i].bytes.size());
    const std::uint32_t size = static_cast<std::uint32_t>(entries[i].bytes.size());
    if (entries[i].bytes.size() > 0xFFFFFFFFull) {
      error = "zip: a member past 4 GiB is not stateable in a 32-bit zip";
      return false;
    }
    offsets[i] = offset;
    out.append("\x50\x4b\x03\x04", 4); // local file header
    put16(out, 20);                    //   version needed
    put16(out, 0);                     //   flags
    put16(out, 0);                     //   method: store
    put16(out, 0);                     //   time: zero by law
    put16(out, 0x0021);                //   date: 1980-01-01, the zero of the format
    put32(out, crc);
    put32(out, size); //   compressed size
    put32(out, size); //   uncompressed size
    put16(out, static_cast<std::uint32_t>(entries[i].name.size()));
    put16(out, 0); //   extra length
    out.append(entries[i].name);
    out.append(reinterpret_cast<const char*>(entries[i].bytes.data()), entries[i].bytes.size());
    offset += 30 + entries[i].name.size() + entries[i].bytes.size();
  }
  const std::uint64_t cd_offset = offset;
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const std::uint32_t crc = crc32_of(entries[i].bytes.data(), entries[i].bytes.size());
    const std::uint32_t size = static_cast<std::uint32_t>(entries[i].bytes.size());
    out.append("\x50\x4b\x01\x02", 4); // central directory
    put16(out, 20);                    //   version made by
    put16(out, 20);                    //   version needed
    put16(out, 0);                     //   flags
    put16(out, 0);                     //   method: store
    put16(out, 0);                     //   time
    put16(out, 0x0021);                //   date
    put32(out, crc);
    put32(out, size);
    put32(out, size);
    put16(out, static_cast<std::uint32_t>(entries[i].name.size()));
    put16(out, 0); //   extra length
    put16(out, 0); //   comment length
    put16(out, 0); //   disk number
    put16(out, 0); //   internal attributes
    put32(out, 0); //   external attributes
    put32(out, offsets[i]);
    out.append(entries[i].name);
  }
  const std::uint64_t cd_size = out.size() - cd_offset;
  if (entries.size() > 0xFFFF) {
    error = "zip: more members than a 16-bit count states";
    return false;
  }
  out.append("\x50\x4b\x05\x06", 4); // end of central directory
  put16(out, 0);                     //   this disk
  put16(out, 0);                     //   cd disk
  put16(out, static_cast<std::uint32_t>(entries.size()));
  put16(out, static_cast<std::uint32_t>(entries.size()));
  put32(out, cd_size);
  put32(out, cd_offset);
  put16(out, 0); //   comment length
  return true;
}

bool zipRead(const std::string& bytes, std::vector<ZipFile>& out, std::string& error) {
  out.clear();
  error.clear();
  if (bytes.size() < 22) {
    error = "zip: too short to carry an end-of-central-directory record";
    return false;
  }
  std::size_t eocd = std::string::npos;
  const std::size_t floor = bytes.size() - 22 > 65535 ? bytes.size() - 22 - 65535 : 0;
  for (std::size_t i = bytes.size() - 22;; --i) {
    if (bytes.compare(i, 4, "\x50\x4b\x05\x06", 4) == 0) {
      eocd = i;
      break;
    }
    if (i == floor)
      break;
  }
  if (eocd == std::string::npos) {
    error = "zip: no end-of-central-directory record stands in the tail";
    return false;
  }
  const std::uint32_t count = get16(bytes.data() + eocd + 10);
  const std::uint32_t cd_size = get32(bytes.data() + eocd + 12);
  const std::uint32_t cd_offset = get32(bytes.data() + eocd + 16);
  if (cd_offset + cd_size > eocd) {
    error = "zip: the central directory the record states runs past the record itself";
    return false;
  }
  std::size_t at = cd_offset;
  std::uint32_t seen = 0;
  while (seen < count) {
    if (at + 46 > bytes.size() || bytes.compare(at, 4, "\x50\x4b\x01\x02", 4) != 0) {
      error = "zip: the central directory ends before its count is reached";
      return false;
    }
    const std::uint32_t method = get16(bytes.data() + at + 10);
    if (method != 0) {
      error = "zip: member stored by method " + std::to_string(method) +
              ", which this layer does not carry";
      return false;
    }
    const std::uint32_t name_len = get16(bytes.data() + at + 28);
    const std::uint32_t extra_len = get16(bytes.data() + at + 30);
    const std::uint32_t comment_len = get16(bytes.data() + at + 32);
    const std::uint32_t local = get32(bytes.data() + at + 42);
    const std::uint32_t csize = get32(bytes.data() + at + 20);
    if (at + 46 + name_len + extra_len + comment_len > bytes.size()) {
      error = "zip: a central directory entry runs past the end of the file";
      return false;
    }
    const std::string name(bytes.data() + at + 46, name_len);
    if (local + 30 > bytes.size() || bytes.compare(local, 4, "\x50\x4b\x03\x04", 4) != 0) {
      error = "zip: no local header stands at the offset the directory states for \"" + name + "\"";
      return false;
    }
    const std::uint32_t l_name_len = get16(bytes.data() + local + 26);
    const std::uint32_t l_extra_len = get16(bytes.data() + local + 28);
    // The body length the local header states and the directory's csize must
    // agree; the local extra field may differ from the directory's, which is
    // legal, so the body is taken where the local header says it is.
    const std::uint32_t l_csize = get32(bytes.data() + local + 18);
    if (l_csize != csize) {
      error = "zip: the local header of \"" + name + "\" states a size the directory denies";
      return false;
    }
    const std::uint64_t body_at = static_cast<std::uint64_t>(local) + 30 + l_name_len + l_extra_len;
    if (body_at + csize > bytes.size()) {
      error = "zip: the member body of \"" + name + "\" runs past the end of the file";
      return false;
    }
    ZipFile f;
    f.name = name;
    f.local_offset = local;
    const std::uint8_t* body = reinterpret_cast<const std::uint8_t*>(bytes.data()) + body_at;
    f.bytes.assign(body, body + csize);
    const std::uint32_t stated_crc = get32(bytes.data() + at + 16);
    if (stated_crc != crc32_of(f.bytes.data(), f.bytes.size())) {
      error = "zip: the member \"" + name + "\" does not carry the checksum the directory states";
      return false;
    }
    out.push_back(std::move(f));
    at += 46 + name_len + extra_len + comment_len;
    ++seen;
  }
  if (seen != count) {
    error = "zip: the central directory count and its walk disagree";
    return false;
  }
  return true;
}

} // namespace gitcore
} // namespace ols