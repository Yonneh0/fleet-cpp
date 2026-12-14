// statussvc.cpp — the three status doors, serialized by hand: the shapes are
// small and fixed, read by web/monitor.js and web/common.js, and a hand
// serializer keeps exactly the field set the pages read and nothing invented.
#include "servers/statussvc.hpp"
#include "core/version.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <string>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fleet::statussvc {
namespace {

std::string escape(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (const char ch : s) {
    switch (ch) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (static_cast<unsigned char>(ch) < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned char>(ch));
        out += buf;
      } else {
        out.push_back(ch);
      }
    }
  }
  out.push_back('"');
  return out;
}

std::string host_name() {
  std::array<char, 256> buf{};
#ifdef _WIN32
  DWORD n = static_cast<DWORD>(buf.size());
  if (!GetComputerNameA(buf.data(), &n))
    buf[0] = '\0';
#else
  if (::gethostname(buf.data(), buf.size() - 1) != 0)
    buf[0] = '\0';
#endif
  return std::string(buf.data());
}

std::string os_word() {
#ifdef _WIN32
  return "windows";
#else
  return "linux";
#endif
}

// Epoch seconds from a civil date (Howard Hinnant's days_from_civil): the
// compile stamp arrives as __DATE__/__TIME__ text and the page counts from that
// moment, so the conversion is exact and dependency-free.
int64_t days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

int64_t compile_epoch() {
  static const char* const months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                       "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  char mon[4] = {0};
  int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
  if (std::sscanf(__DATE__, "%3s %d %d", mon, &day, &year) != 3)
    return 0;
  if (std::sscanf(__TIME__, "%d:%d:%d", &hh, &mm, &ss) != 3)
    return 0;
  int mo = 0;
  for (int i = 0; i < 12; ++i) {
    if (std::string(mon) == months[i]) {
      mo = i + 1;
      break;
    }
  }
  if (mo == 0)
    return 0;
  return days_from_civil(year, mo, day) * 86400 + hh * 3600 + mm * 60 + ss;
}

// The newest regular file under `dir`, as (epoch seconds, name). A directory
// that cannot be opened answers (0, "") and the page then says the page files
// were not read, which is the truth of a missing web dir.
std::pair<int64_t, std::string> newest_under(const std::string& dir) {
  std::error_code ec;
  int64_t best = 0;
  std::string best_name;
  for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
    if (ec)
      break;
    if (!entry.is_regular_file(ec))
      continue;
    const std::filesystem::file_time_type t = entry.last_write_time(ec);
    if (ec)
      continue;
    // The clock law imagesvc.cpp:171-188 and session_push_svc.cpp:703-716 carry:
    // file_clock's epoch is this libc's own, so rebase through now() instead of
    // trusting a to_sys bridge — the two clocks share a rate, not an origin.
    const auto fn = std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch());
    const auto fnow = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::file_clock::now().time_since_epoch());
    const auto snow = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::system_clock::now().time_since_epoch());
    const int64_t at = std::chrono::duration_cast<std::chrono::seconds>(fn - fnow + snow).count();
    if (at >= best) {
      best = at;
      best_name = entry.path().filename().string();
    }
  }
  return {best, best_name};
}

} // namespace

std::string system_json(const std::string& webdir) {
  const auto [webui_at, webui_file] = newest_under(webdir);
  std::string out = "{";
  out += "\"compiled_at\":" + std::to_string(compile_epoch()) + ",";
  out += "\"compiled\":" + escape(std::string(__DATE__) + " " + __TIME__) + ",";
  out += "\"version\":" + escape(fleet::version::version_string()) + ",";
  out += "\"commit\":" + escape(fleet::version::commit()) + ",";
  out += "\"webui_at\":" + std::to_string(webui_at) + ",";
  out += "\"webui_file\":" + escape(webui_file) + ",";
  out += "\"hostname\":" + escape(host_name()) + ",";
  out += "\"os\":" + escape(os_word()) + ",";
  out += "\"backend\":\"ggml-vulkan\"";
  out += "}";
  return out;
}

std::string peers_json() {
  return "{\"peers\":[],\"self\":{\"name\":" + escape(host_name()) + "}}";
}

std::string monitor_json(const counts& c) {
  std::string out = "{";
  // standing is the ledger's count; unmeasured is what this machine cannot
  // weigh (matrix row 422): running/cancelling work always, and queued work
  // too until the machine has stated a cost for its kind. left_s exists only
  // when queued work can be weighed at that stated cost — an absent key is
  // the honest "no clock can be set", which the page names rather than
  // invents.
  const std::size_t costed = c.last_image_s > 0 ? c.queued : 0;
  std::string queue = "\"standing\":" + std::to_string(c.active) +
                      ",\"unmeasured\":" + std::to_string(c.active - costed);
  if (c.queued > 0 && c.last_image_s > 0)
    queue += ",\"left_s\":" + std::to_string(static_cast<double>(c.queued) * c.last_image_s);
  out += "\"queue\":{" + queue + "},";
  out += "\"summary\":{\"retained\":" + std::to_string(c.retained) +
         ",\"active\":" + std::to_string(c.active) +
         ",\"image\":{\"last_s\":" + std::to_string(c.last_image_s) +
         "},\"voice\":{\"last_s\":" + std::to_string(c.last_voice_s) + "}},";
  out += "\"jobs\":[],\"models\":[],";
  if (!c.engine_absence.empty())
    out += "\"engine_absence\":" + escape(c.engine_absence) + ",";
  out += "\"system\":{}";
  out += "}";
  return out;
}

} // namespace fleet::statussvc
