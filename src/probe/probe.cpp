// fleet-probe — MODULE 2: one-shot Linux host metrics probe.
// Contract: prints EXACTLY ONE compact JSON line to stdout (no pretty-print, no trailing
// junk) and exits 0 — always. A metric that could not be observed is `null`; it is NEVER
// 0 and NEVER -1 (honesty: null = unobserved, a number = observed).
// Self-contained by design: no fleet headers, no fleet libs — only libstdc++/libc — because
// the binary is copied to remote hosts and executed there.
// Build (Linux only; reads /proc and /sys):
//   g++ -std=c++23 -O2 -Wall -Wextra -o fleet-probe src/probe/probe.cpp
//
// ---- MODULE 2b extension (ctrl-srv staging, 2026-12-01) --------------------------
// THREE new top-level keys, appended after "gpu" so every existing key keeps its exact
// position and text:
//   "cpu_model"  first model name from /proc/cpuinfo ("model name" on x86, "Model" on ARM);
//                unobserved -> null, never a guessed vendor string.
//   "cpu_cores"  nproc-equivalent: count of "processor" records in /proc/cpuinfo (>=1);
//                unreadable cpuinfo -> null, never 0.
//   "hostname"   gethostname(); any failure or empty result is the sentinel "unknown".
// TWO audit hardening fixes in this same file:
//   (A) the nvidia-smi CSV row is now parsed quote-aware (RFC 4180 quoting) and must split
//       into EXACTLY the 7 queried columns. The old `f.size() < 7` guard accepted a GPU
//       name containing a comma and shifted all six numeric fields left — plausible-wrong
//       numbers with no refusal. Such a row is now dropped (unobserved).
//   (B) j_esc now validates UTF-8: bytes >= 0x80 that are not part of a well-formed
//       sequence become U+FFFD instead of being emitted raw. /proc/mounts octal escapes can
//       decode to raw non-UTF-8 bytes, and those emitted raw produce strictly-invalid JSON
//       that the project's own strict parser rejects (core/json.hpp:55-56).
// Everything else — every other key, every collector, the nulls discipline, one line,
// one write, exit 0 — is byte-identical to the committed probe (d363d9c9).
//
// ---- MODULE 2c extension (P13-A monitor parity, 2026-12-02) -------
// ADDITIVE ONLY, and it holds on the wire, not just in intent: no existing key is renamed,
// retargeted, moved or deleted, and every existing key keeps its exact byte position. New
// keys are appended LAST inside their own object, the same rule the 2b block above follows.
// The collector reads probe JSON by named path (collector.cpp:466-559) and never enumerates
// keys, which is why this is safe — it already ignores two keys the schema does not carry
// ("source" at :547-549, top-level "hostname" at :554-556).
// gpu[] (AMD path; every number below is read from sysfs, unobserved stays null):
//   "clock_mhz"          current graphics clock — <dev>/hwmon/hwmonN/freq1_input, the one
//                        freq1_label calls "sclk".
//   "clock_max_mhz"      highest clock level the driver advertises in <dev>/pp_dpm_sclk.
//   "mem_clock_mhz"      current memory (HBM) clock — freq2_input, labelled "mclk".
//   "mem_clock_max_mhz"  highest level in <dev>/pp_dpm_mclk.
//   "fan_rpm"            the raw fanN_input revolution count. It is NOT "fan_pct": that one
//                        only exists where a fanN_max lets the count be normalized, so a
//                        card with a bare fan1_input reports nothing today. On the NUC's
//                        Vega M both stay null — measured, there is no fan*_input and no pwm*
//                        anywhere under /sys/class/hwmon on this box.
//   "power_max_w"        the power limit the driver is enforcing, from <dev>/hwmon/hwmonN/
//                        power1_cap. Beside "power_w" that is the shape the monitor card shows
//                        ("5.0 W max 75.0 W" here). A cap of 0 is NOT a limit (power1_cap_min
//                        is literally 0 on this card), so 0 stays unobserved.
// AMENDED by ruling 2026-12-02 (the one existing-field exception, granted because the source
// was MEASURED live): the AMD row's `"power_w"` is no longer hardcoded
// null. Same key, same position (between temp_c and fan_pct), same type — the source is now
// <dev>/hwmon/hwmonN/power1_input (label "PPT" = package power tracking on this card), read
// 5008000 uW = 5.0 W idle as yonneh. Null only when the read fails; never zero-filled.
// net[]:
//   "link_mbps"          negotiated link rate from /sys/class/net/<if>/speed. A link that is
//                        down answers "-1" and a driver that does not implement the attribute
//                        fails the read (wlp6s0 here: "Invalid argument"). iv() rejects
//                        negatives, so both cases are unobserved and -1 never reaches the
//                        wire. eno1 measures 1000 (1 GbE, not 2.5).
// disk[]:
//   "rd_mibs", "wr_mibs" read/write throughput over the SAME ~500 ms window the net rates
//                        already use, from /proc/diskstats (512-byte sectors, kernel ABI),
//                        looked up by the mount's resolved device name, because /proc/mounts
//                        calls this box's root "/dev/mapper/ubuntu--vg-ubuntu--lv" while
//                        /proc/diskstats calls the same device "dm-0".
// NOT touched, deliberately:
//   (1) the nvidia path's query string and its 7-column guard — no Linux+nvidia host exists
//       in config/board.toml to measure against (x1/n100/msi are Windows and never run this
//       probe), and that guard is audit fix (A) above. Widening it on a box that cannot be
//       checked is how plausible-wrong numbers get shipped.
//   (2) the AMD row's existing `"power_w": null` hardcode — RESOLVED BY RULING, see the
//       AMENDED block above: it now carries power1_input. Everything ELSE in this file that
//       hardcodes null (the nvidia path's fields, the CPU power_w RAPL chain) stays as it
//       was: an additive lane may only change an existing field it has measured at the
//       source, and no other host was available to measure.
// No Windows build of this file exists or is claimed (docs: collector.cpp:453 refuses a
// windows probe), so every field above is Linux-only exactly like the rest of the probe.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1 // opendir/readdir/statvfs/sysconf/popen/nanosleep visibility
#endif
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN // windows.h would otherwise pull winsock v1 and the
#endif                      // compat layer's winsock2.h would redefine it
#include <windows.h>        // the _WIN32 collector branches below name Win32 APIs; this
                            // include was missing, so those branches never compiled
#endif
#include <algorithm>
#include <clocale> // setlocale
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring> // strchr
#include <ctime>
#include <dirent.h>
#include <optional>
#include <string>
#include <sys/statvfs.h>
#include <unistd.h>
#include <vector>

namespace {

// ---- generic helpers ------------------------------------------------------
// Whole-file read; empty result = unobserved. procfs/sysfs files report st_size 0, so this
// reads in a loop instead of trusting the size.
std::string slurp(const std::string& path) {
  std::string out;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[4096];
    std::size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0)
      out.append(buf, n);
    std::fclose(f);
  }
  return out;
}

std::optional<double> num(const std::string& s) {
  const char* p = s.c_str();
  char* end = nullptr;
  const double v = std::strtod(p, &end);
  if (end == p || !std::isfinite(v))
    return std::nullopt; // "[N/A]" and friends land here
  return v;
}

std::optional<double> read_num_file(const std::string& path) { return num(slurp(path)); }

// Metric-field parse. allow_neg=false also rejects negatives, so a vendor "-1" placeholder
// can never reach the wire: null stays the only "unobserved" marker.
std::optional<long long> iv(const std::string& s, bool allow_neg = false) {
  const auto v = num(s);
  if (!v || (!allow_neg && *v < 0))
    return std::nullopt;
  return std::llround(*v);
}

std::optional<double> dv(const std::string& s, bool allow_neg = false) {
  const auto v = num(s);
  if (!v || (!allow_neg && *v < 0))
    return std::nullopt;
  return *v;
}

// Rounded int view of an optional with a scale divisor (bytes -> MiB, etc.).
std::optional<long long> scaled(const std::optional<double>& v, double divisor) {
  if (!v || divisor <= 0.0)
    return std::nullopt;
  return std::llround(*v / divisor);
}

std::string trim(std::string s) {
  const char* w = " \t\r\n";
  const std::size_t b = s.find_first_not_of(w);
  if (b == std::string::npos)
    return std::string();
  const std::size_t last = s.find_last_not_of(w);
  s.erase(last + 1);
  s.erase(0, b);
  return s;
}

std::vector<std::string> split(const std::string& s, char ch) {
  std::vector<std::string> out;
  std::size_t b = 0;
  for (;;) {
    const std::size_t k = s.find(ch, b);
    if (k == std::string::npos) {
      out.push_back(s.substr(b));
      break;
    }
    out.push_back(s.substr(b, k - b));
    b = k + 1;
  }
  return out;
}

std::vector<std::string> split_ws(const std::string& s) {
  const char* w = " \t\r\n";
  std::vector<std::string> out;
  std::size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && std::strchr(w, s[i]) != nullptr)
      ++i;
    const std::size_t b = i;
    while (i < s.size() && std::strchr(w, s[i]) == nullptr)
      ++i;
    if (i > b)
      out.push_back(s.substr(b, i - b));
  }
  return out;
}

bool all_digits(const std::string& s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Iterate entry names of a directory ("."/".." skipped). A missing directory simply yields
// no iterations, which the callers read as "unobserved".
template <class Fn> void each_name(const std::string& dir, Fn&& fn) {
  DIR* d = opendir(dir.c_str());
  if (d == nullptr)
    return;
  while (const dirent* e = readdir(d)) {
    const std::string nm = e->d_name;
    if (nm != "." && nm != "..")
      fn(nm);
  }
  closedir(d);
}

// /proc/mounts escapes unusual bytes as \040-style octal; decode so the path we statvfs()
// and the path we print are the same real mount.
std::string unescape_oct(const std::string& s) {
  std::string out;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size() && all_digits(s.substr(i + 1, 3))) {
      out += static_cast<char>(std::atoi(s.substr(i + 1, 3).c_str()));
      i += 3;
    } else {
      out += s[i];
    }
  }
  return out;
}

// ---- JSON emission (compact, one line, locale-independent) ----------------
// Length of the well-formed UTF-8 sequence starting at s[i] (1..4), or 0 when the bytes
// there are not valid UTF-8. Rejects continuation bytes as leads (0x80-0xBF), the overlong
// leads 0xC0/0xC1, surrogates U+D800..U+DFFF (0xED + 0xA0..0xBF), and >U+10FFFF
// (0xF5-0xFF) — exactly the set core/json.hpp rejects (json.hpp:55-56: "invalid UTF-8 anywhere in
// text"), so nothing this probe prints can fail to re-parse with our own parser.
std::size_t utf8_len(const std::string& s, std::size_t i) {
  const unsigned char c0 = static_cast<unsigned char>(s[i]);
  auto cont = [&](std::size_t k) {
    if (k >= s.size())
      return false;
    const unsigned char c = static_cast<unsigned char>(s[k]);
    return c >= 0x80 && c <= 0xBF;
  };
  auto cont_range = [&](std::size_t k, unsigned char lo, unsigned char hi) {
    if (k >= s.size())
      return false;
    const unsigned char c = static_cast<unsigned char>(s[k]);
    return c >= lo && c <= hi;
  };
  if (c0 <= 0x7F)
    return 1;
  if (c0 >= 0xC2 && c0 <= 0xDF)
    return cont(i + 1) ? 2 : 0;
  if (c0 == 0xE0)
    return (cont_range(i + 1, 0xA0, 0xBF) && cont(i + 2)) ? 3 : 0;
  if (c0 >= 0xE1 && c0 <= 0xEC)
    return (cont(i + 1) && cont(i + 2)) ? 3 : 0;
  if (c0 == 0xED)
    return (cont_range(i + 1, 0x80, 0x9F) && cont(i + 2)) ? 3 : 0; // no surrogates
  if (c0 >= 0xEE && c0 <= 0xEF)
    return (cont(i + 1) && cont(i + 2)) ? 3 : 0;
  if (c0 == 0xF0)
    return (cont_range(i + 1, 0x90, 0xBF) && cont(i + 2) && cont(i + 3)) ? 4 : 0;
  if (c0 >= 0xF1 && c0 <= 0xF3)
    return (cont(i + 1) && cont(i + 2) && cont(i + 3)) ? 4 : 0;
  if (c0 == 0xF4)
    return (cont_range(i + 1, 0x80, 0x8F) && cont(i + 2) && cont(i + 3)) ? 4 : 0;
  return 0; // 0x80-0xC1 and 0xF5-0xFF are never valid leads
}

void j_esc(const std::string& in, std::string& out) {
  out += '"';
  for (std::size_t i = 0; i < in.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(in[i]);
    switch (c) {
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
      if (c < 0x20) {
        char u[8];
        std::snprintf(u, sizeof u, "\\u%04x", static_cast<unsigned>(c));
        out += u;
      } else if (c < 0x80) {
        out += static_cast<char>(c);
      } else {
        // Audit fix (B): valid UTF-8 sequences pass through byte-for-byte, so ordinary
        // non-ASCII names stay readable. A byte that is NOT part of a valid sequence
        // (typical after unescape_oct() turns \271 into a raw Latin-1 byte) becomes
        // U+FFFD — one replacement character per bad byte. Exotic mount names therefore
        // show as U+FFFD rather than corrupting the whole line for strict parsers.
        const std::size_t len = utf8_len(in, i);
        if (len == 0) {
          out += "\xEF\xBF\xBD"; // U+FFFD REPLACEMENT CHARACTER
        } else {
          out.append(in, i, len);
          i += len - 1;
        }
      }
    }
  }
  out += '"';
}

void key_at(std::string& o, bool& first, const char* key) {
  if (!first)
    o += ',';
  first = false;
  o += '"';
  o += key;
  o += "\":";
}

void kv_s(std::string& o, bool& first, const char* key, const std::string& v) {
  key_at(o, first, key);
  j_esc(v, o);
}

// Optional string: an unobserved string is `null`, exactly like the numeric fields.
void kv_os(std::string& o, bool& first, const char* key, const std::optional<std::string>& v) {
  key_at(o, first, key);
  if (v) {
    j_esc(*v, o);
  } else {
    o += "null";
  }
}

void kv_i(std::string& o, bool& first, const char* key, const std::optional<long long>& v) {
  key_at(o, first, key);
  o += v ? std::to_string(*v) : "null";
}

// Prec is a template parameter so the snprintf width is a constant expression: the 512-byte
// buffer is provably enough for any finite double, which keeps -Wall (-Wformat-truncation)
// quiet. A non-finite value is reported as null, never as "nan"/"inf" (invalid JSON).
template <int Prec>
void kv_d(std::string& o, bool& first, const char* key, const std::optional<double>& v) {
  key_at(o, first, key);
  char b[512];
  if (v && std::snprintf(b, sizeof b, "%.*f", Prec, *v) > 0) {
    o += b;
  } else {
    o += "null";
  }
}

// A section already rendered to JSON text (an object/array built by a probe_* fn).
void kv_raw(std::string& o, bool& first, const char* key, const std::string& prebuilt) {
  key_at(o, first, key);
  o += prebuilt;
}

// A collector that throws (bad_alloc while growing a string) is an unobserved metric.
template <class Fn> auto guarded(Fn&& fn) noexcept -> decltype(fn()) {
  try {
    return fn();
  } catch (...) {
    return std::nullopt;
  }
}

// An array section that throws still ends up a valid empty array, never half an array.
template <class Fn> void build_array(std::string& out, Fn&& fn) {
  out = "[]";
  try {
    fn(out);
  } catch (...) {
    out = "[]";
  }
}

// ---- scalar collectors ---------------------------------------------------
std::optional<long long> probe_up_s() {
#if defined(_WIN32)
  // GetTickCount64 is time since boot, same meaning as /proc/uptime's first field. It is
  // monotonic and cannot fail, so there is no nullopt path here by design.
  return static_cast<long long>(::GetTickCount64() / 1000ULL);
#else
  const auto s = num(slurp("/proc/uptime")); // "12345.67 9999.00" -> 12345.67
  if (!s || *s < 0)
    return std::nullopt;
  return std::llround(*s);
#endif
}

// Percent of total CPU capacity, from the 1-minute load average.
std::optional<double> probe_load_pct() {
#if defined(_WIN32)
  // Windows has no load average. GetSystemTimes returns CUMULATIVE idle/kernel/user, and
  // kernel already includes idle, so busy = (kernel + user) - idle. One sample is not a
  // rate, so this samples twice 200 ms apart - the probe is a one-shot per interval, which
  // is the same information /proc/loadavg encodes as an average over a window.
  FILETIME i1{}, k1{}, u1{}, i2{}, k2{}, u2{};
  if (!::GetSystemTimes(&i1, &k1, &u1))
    return std::nullopt;
  ::Sleep(200);
  if (!::GetSystemTimes(&i2, &k2, &u2))
    return std::nullopt;
  auto to_ull = [](const FILETIME& t) -> unsigned long long {
    return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime;
  };
  const unsigned long long idle = to_ull(i2) - to_ull(i1);
  const unsigned long long total = (to_ull(k2) - to_ull(k1)) + (to_ull(u2) - to_ull(u1));
  if (total == 0 || total < idle)
    return std::nullopt; // clock granularity or backwards
  return static_cast<double>(total - idle) * 100.0 / static_cast<double>(total);
#else
  const auto l1 = num(slurp("/proc/loadavg"));
  if (!l1)
    return std::nullopt;
  const long n = sysconf(_SC_NPROCESSORS_ONLN);
  if (n <= 0)
    return std::nullopt;
  return *l1 * 100.0 / static_cast<double>(n);
#endif
}

// First CPU model name in /proc/cpuinfo: "model name\t: AMD Ryzen 7 …" on x86 (first
// record wins — all records of one socket are identical), "Model\t: …" on ARM boards.
// Neither present (or both empty) -> unobserved; the probe never invents a vendor string.
std::optional<std::string> probe_cpu_model() {
#if defined(_WIN32)
  // The registry is where Windows keeps what Linux puts in /proc/cpuinfo. Reading the
  // first logical processor's string, matching the "first record wins" rule below.
  char buf[256];
  DWORD len = sizeof buf;
  if (::RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     "ProcessorNameString", RRF_RT_REG_SZ, nullptr, buf, &len) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  const std::string v = trim(std::string(buf, len > 0 ? len - 1 : 0));
  return v.empty() ? std::nullopt : std::optional<std::string>(v);
#else
  std::optional<std::string> arm_model; // kept aside: x86's "model name" takes precedence
  for (const std::string& line : split(slurp("/proc/cpuinfo"), '\n')) {
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos)
      continue;
    const std::string key = trim(line.substr(0, colon));
    const std::string val = trim(line.substr(colon + 1));
    if (val.empty())
      continue;
    if (key == "model name")
      return val;
    if (key == "Model" && !arm_model)
      arm_model = val;
  }
  return arm_model;
#endif
}

// nproc-equivalent core count: /proc/cpuinfo carries one "processor" record per logical
// core, so counting those records is what `nproc` reports on the same box. Counted here
// rather than via sysconf so the printed number matches the file the reader can inspect;
// probe_load_pct() still divides by sysconf(_SC_NPROCESSORS_ONLN) exactly as before.
// Zero records means the read failed (empty file), which is unobserved, not 0 cores.
std::optional<long long> probe_cpu_cores() {
#if defined(_WIN32)
  // ALL_PROCESSOR_GROUPS counts logical processors across every group, which is the
  // nproc-equivalent number on Windows (this box has more than 64 in one group possible,
  // so the group-aware call matters and GetNumberOfProcessors() would be the wrong tool).
  const DWORD n = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  if (n == 0 || n == static_cast<DWORD>(-1))
    return std::nullopt;
  return static_cast<long long>(n);
#else
  long long n = 0;
  for (const std::string& line : split(slurp("/proc/cpuinfo"), '\n')) {
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos)
      continue;
    if (trim(line.substr(0, colon)) == "processor")
      ++n;
  }
  if (n <= 0)
    return std::nullopt;
  return n;
#endif
}

// Fixed buffer; any syscall failure, truncation to empty, or whitespace-only result is the
// documented sentinel "unknown" (this key is a string by contract, and "unknown" reads
// honestly on the board where a bare null would look like a metric that failed to load).
std::string probe_hostname() {
  char buf[256];
  buf[0] = '\0';
  if (gethostname(buf, sizeof buf - 1) != 0)
    return "unknown";
  buf[sizeof buf - 1] = '\0'; // older kernels truncate silently without NUL-terminating
  const std::string h = trim(buf);
  return h.empty() ? std::string("unknown") : h;
}

std::optional<long long> probe_clock_mhz() {
#if defined(_WIN32)
  // "~MHz" is the current clock the kernel updates for that logical processor - the
  // closest Windows equivalent to scaling_cur_freq, and deliberately NOT MaxMHz.
  DWORD mhz = 0;
  DWORD len = sizeof mhz;
  if (::RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     "~MHz", RRF_RT_REG_DWORD, nullptr, &mhz, &len) == ERROR_SUCCESS &&
      mhz > 0) {
    return static_cast<long long>(mhz);
  }
  return std::nullopt; // no WMI: temperature and power stay unobserved, not guessed
#else
  if (auto khz = read_num_file("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq");
      khz && *khz > 0) {
    return std::llround(*khz / 1000.0); // kHz -> MHz
  }
  const std::string ci = slurp("/proc/cpuinfo");
  for (std::size_t p = ci.find("cpu MHz"); p != std::string::npos; p = ci.find("cpu MHz", p + 7)) {
    const std::size_t colon = ci.find(':', p);
    if (colon == std::string::npos)
      break;
    if (auto mhz = num(ci.substr(colon + 1)); mhz && *mhz > 0)
      return std::llround(*mhz);
  }
  return std::nullopt;
#endif
}

// Hottest reading across hwmon chips that really are the CPU.
std::optional<double> probe_cpu_temp_c() {
  std::optional<double> best;
  each_name("/sys/class/hwmon", [&](const std::string& hw) {
    const std::string dir = "/sys/class/hwmon/" + hw;
    const std::string chip = trim(slurp((dir + "/name").c_str()));
    if (chip != "coretemp" && chip != "k10temp" && chip != "cpu_thermal")
      return;
    each_name(dir, [&](const std::string& fn) {
      if (!fn.starts_with("temp") || !fn.ends_with("_input"))
        return;
      if (const auto milli = read_num_file(dir + "/" + fn)) {
        const double c = *milli / 1000.0;
        if (!best || c > *best)
          best = c;
      }
    });
  });
  return best;
}

// Batteries/PSUs that publish instantaneous power: sum of power_now (uW -> W).
std::optional<double> probe_power_now() {
  double sum = 0.0;
  int found = 0;
  each_name("/sys/class/power_supply", [&](const std::string& sup) {
    if (const auto uw = read_num_file("/sys/class/power_supply/" + sup + "/power_now")) {
      sum += *uw;
      ++found;
    }
  });
  if (found == 0)
    return std::nullopt;
  return sum / 1e6;
}

// Package-level RAPL energy (uJ). Only top-level "intel-rapl:N" domains; the nested
// "intel-rapl:N:M" dirs are scopes of the same socket and would double-count.
std::optional<double> rapl_uj_sum() {
  double sum = 0.0;
  int found = 0;
  each_name("/sys/class/powercap", [&](const std::string& nm) {
    if (!nm.starts_with("intel-rapl:"))
      return; // "intel-rapl:" is 11 chars long
    if (nm.find(':', 11) != std::string::npos)
      return; // nested domain
    if (const auto uj = read_num_file("/sys/class/powercap/" + nm + "/energy_uj")) {
      sum += *uj;
      ++found;
    }
  });
  if (found == 0)
    return std::nullopt;
  return sum;
}

struct MemVals {
  std::optional<double> used_gib, total_gib, swap_used_gib;
};

// used = MemTotal - MemAvailable (what "free" reports as used); all in kB per line.
MemVals probe_mem() {
  MemVals m;
#if defined(_WIN32)
  // GlobalMemoryStatusEx is the direct equivalent: used = total - available, matching the
  // MemTotal - MemAvailable rule above (Windows' "available" is likewise the amount
  // obtainable without paging, not free-plus-every-cache). Page file stands in for swap;
  // ullTotalPageFile already includes physical memory, so the Linux "swap" number and this
  // one are NOT the same quantity - the board labels the column swap_used_gib and on Windows
  // that label is approximate, which is stated here rather than hidden in a number.
  MEMORYSTATUSEX st{};
  st.dwLength = sizeof st;
  if (!::GlobalMemoryStatusEx(&st))
    return m;
  const double k = 1073741824.0; // bytes per GiB
  m.total_gib = static_cast<double>(st.ullTotalPhys) / k;
  m.used_gib = static_cast<double>(st.ullTotalPhys - st.ullAvailPhys) / k;
  if (st.ullTotalPageFile >= st.ullAvailPageFile) {
    m.swap_used_gib = static_cast<double>(st.ullTotalPageFile - st.ullAvailPageFile) / k;
  }
  return m;
#else
  double total = 0.0, avail = 0.0, swap_total = 0.0, swap_free = 0.0;
  bool have_total = false, have_avail = false, have_st = false, have_sf = false;
  for (const std::string& line : split(slurp("/proc/meminfo"), '\n')) {
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos)
      continue;
    const auto v = num(line.substr(colon + 1));
    if (!v)
      continue;
    const std::string key = line.substr(0, colon);
    if (key == "MemTotal") {
      total = *v;
      have_total = true;
    } else if (key == "MemAvailable") {
      avail = *v;
      have_avail = true;
    } else if (key == "SwapTotal") {
      swap_total = *v;
      have_st = true;
    } else if (key == "SwapFree") {
      swap_free = *v;
      have_sf = true;
    }
  }
  const double k = 1048576.0; // kB per GiB
  if (have_total)
    m.total_gib = total / k;
  if (have_total && have_avail && total >= avail)
    m.used_gib = (total - avail) / k;
  if (have_st && have_sf && swap_total >= swap_free)
    m.swap_used_gib = (swap_total - swap_free) / k;
  return m;
#endif
}

// ---- array collectors ----------------------------------------------------
bool wanted_fstype(const std::string& fs) {
  static const char* const kFs[] = {"ext4", "xfs", "btrfs", "vfat", "ntfs", "ntfs3", "zfs"};
  for (const char* k : kFs) {
    if (fs == k)
      return true;
  }
  return false;
}

// ---- disk throughput sampling (P13-A; the rates are appended to each disk row) ----------
struct DiskSample {
  std::string name;                  // the name /proc/diskstats prints: "dm-0", "nvme0n1p3"
  unsigned long long rd = 0, wr = 0; // sectors
};

// Absolute sector counters from /proc/diskstats. The unit is 512-byte sectors for every
// device regardless of its logical sector size (kernel ABI), so no queue/logical_sector_size
// read is needed to convert. Field order, zero-based: major minor name reads merged
// sectors_read(5) ms_read writes completed(7) merged sectors_written(9). A line whose two
// fields of interest are not plain digits is not a device row we can account for: skipped.
std::vector<DiskSample> disk_sample() {
  std::vector<DiskSample> rows;
  for (const std::string& line : split(slurp("/proc/diskstats"), '\n')) {
    const std::vector<std::string> f = split_ws(line);
    if (f.size() < 10)
      continue;
    if (!all_digits(f[5]) || !all_digits(f[9]))
      continue;
    rows.push_back(
        {f[2], std::strtoull(f[5].c_str(), nullptr, 10), std::strtoull(f[9].c_str(), nullptr, 10)});
  }
  return rows;
}

const DiskSample* disk_find(const std::vector<DiskSample>& rows, const std::string& name) {
  for (const DiskSample& s : rows) {
    if (s.name == name)
      return &s;
  }
  return nullptr;
}

// Which /proc/diskstats row belongs to a mount. /proc/mounts names this box's root
// "/dev/mapper/ubuntu--vg-ubuntu--lv" and /proc/diskstats names the same device "dm-0", so
// the link is the resolved path's basename: realpath() maps the mapper/symlink forms onto the
// kernel name and leaves a plain partition untouched. A realpath() refusal (a pseudo-mount
// named by UUID=, say) falls back to the raw basename, which then simply finds no row and the
// rate stays unobserved rather than being borrowed from another device.
std::string disk_stat_name(const std::string& dev) {
  char buf[4096];
  const std::string path = ::realpath(dev.c_str(), buf) != nullptr ? std::string(buf) : dev;
  const std::size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// MiB/s across the sampling window. Equal counters are an OBSERVED ZERO — an idle disk is a
// measurement, not a gap, and the Strata card shows 0 B/s for exactly this. A counter that
// went backwards (device removed and re-added between the samples) or a window that was never
// measured is unobserved, and a negative rate is never emitted.
std::optional<double> sect_rate_mibs(unsigned long long a, unsigned long long b, double dt_s) {
  if (dt_s <= 0.0 || b < a)
    return std::nullopt;
  const double mib = 1048576.0;
  return (static_cast<double>(b) - static_cast<double>(a)) * 512.0 / mib / dt_s;
}

// Real filesystems only, first mount wins per device. A mount that statvfs() refuses is
// skipped: an absent row is honest, a row of zeros is a lie.
void probe_disk(const std::vector<DiskSample>& sa, const std::vector<DiskSample>& sb, double dt_s,
                std::string& out) {
  out = "[";
  bool first = true;
  std::vector<std::string> seen;
  for (const std::string& line : split(slurp("/proc/mounts"), '\n')) {
    const std::vector<std::string> f = split_ws(line);
    if (f.size() < 3 || !wanted_fstype(f[2]))
      continue;
    if (std::find(seen.begin(), seen.end(), f[0]) != seen.end())
      continue;
    seen.push_back(f[0]);
    const std::string mnt = unescape_oct(f[1]);
    struct statvfs vs;
    if (statvfs(mnt.c_str(), &vs) != 0)
      continue;
    const double frsize =
        vs.f_frsize ? static_cast<double>(vs.f_frsize) : static_cast<double>(vs.f_bsize);
    const double gib = 1073741824.0;
    const double total = static_cast<double>(vs.f_blocks) * frsize;
    if (total <= 0.0)
      continue;
    const double used = total - static_cast<double>(vs.f_bavail) * frsize; // user-visible
    std::string o = "{";
    bool g = true; // first key of this object: no leading comma
    kv_s(o, g, "mnt", mnt);
    kv_d<1>(o, g, "used_gib", used / gib);
    kv_d<1>(o, g, "total_gib", total / gib);
    kv_i(o, g, "pct", std::llround(used * 100.0 / total));
    // P13-A: this mount's own read/write throughput, appended after "pct" so the existing
    // four keys of the row keep their exact bytes. Both are null when this device has no row
    // in /proc/diskstats or the shared window was never measured — never 0 by default.
    const std::string dname = disk_stat_name(unescape_oct(f[0]));
    const DiskSample* s0 = disk_find(sa, dname);
    const DiskSample* s1 = disk_find(sb, dname);
    std::optional<double> rd_mibs, wr_mibs;
    if (s0 != nullptr && s1 != nullptr) {
      rd_mibs = sect_rate_mibs(s0->rd, s1->rd, dt_s);
      wr_mibs = sect_rate_mibs(s0->wr, s1->wr, dt_s);
    }
    kv_d<2>(o, g, "rd_mibs", rd_mibs);
    kv_d<2>(o, g, "wr_mibs", wr_mibs);
    o += '}';
    if (!first)
      out += ',';
    first = false;
    out += o;
  }
  out += ']';
}

struct NetSample {
  std::string name;
  unsigned long long rx = 0, tx = 0;
};

// Absolute byte counters from /proc/net/dev: rx bytes = field 0, tx bytes = field 8.
std::vector<NetSample> net_sample() {
  std::vector<NetSample> rows;
  for (const std::string& line : split(slurp("/proc/net/dev"), '\n')) {
    const std::size_t colon = line.find(':');
    if (colon == std::string::npos)
      continue; // the two header lines carry no colon
    const std::string name = trim(line.substr(0, colon));
    if (name.empty() || name == "lo")
      continue;
    const std::vector<std::string> f = split_ws(line.substr(colon + 1));
    if (f.size() < 9)
      continue;
    rows.push_back(
        {name, std::strtoull(f[0].c_str(), nullptr, 10), std::strtoull(f[8].c_str(), nullptr, 10)});
  }
  return rows;
}

// Negotiated link rate of one interface in Mbps, from /sys/class/net/<if>/speed (P13-A).
// Two kinds of non-value arrive here and one rule rejects both. An interface that is DOWN
// answers "-1" (enp5s0 here, carrier 0). A driver that does not implement the attribute fails
// the read, so slurp() comes back empty — wlp6s0 answers "Invalid argument", the wireless
// driver publishing its rate somewhere else entirely. iv() with its default allow_neg=false
// rejects both spellings, so the board sees null and "-1" never reaches the wire as if it
// were a speed. The '/' guard is belt-and-braces: kernel interface names carry no slash, and
// this name is the one thing in the function that becomes a path.
std::optional<long long> probe_link_mbps(const std::string& iface) {
  if (iface.find('/') != std::string::npos)
    return std::nullopt;
  return iv(trim(slurp("/sys/class/net/" + iface + "/speed")));
}

// Rates from two absolute samples. A counter that went backwards (interface reset) drops
// that interface rather than inventing a rate.
void probe_net(const std::vector<NetSample>& a, const std::vector<NetSample>& b, double dt_s,
               std::string& out) {
  out = "[";
  bool first = true;
  if (dt_s > 0.0) {
    for (const NetSample& s0 : a) {
      for (const NetSample& s1 : b) {
        if (s1.name != s0.name)
          continue;
        if (s1.rx >= s0.rx && s1.tx >= s0.tx) {
          const double mib = 1048576.0;
          std::string o = "{";
          bool g = true; // first key of this object: no leading comma
          kv_s(o, g, "if", s0.name);
          kv_d<2>(o, g, "rx_mibs",
                  (static_cast<double>(s1.rx) - static_cast<double>(s0.rx)) / mib / dt_s);
          kv_d<2>(o, g, "tx_mibs",
                  (static_cast<double>(s1.tx) - static_cast<double>(s0.tx)) / mib / dt_s);
          // P13-A: appended last, so "if"/"rx_mibs"/"tx_mibs" keep their exact bytes. Null on
          // a down link and on a driver that publishes no rate — the honest answer either way.
          kv_i(o, g, "link_mbps", probe_link_mbps(s0.name));
          o += '}';
          if (!first)
            out += ',';
          first = false;
          out += o;
        }
        break; // found (kept or dropped as a reset); either way stop looking
      }
    }
  }
  out += ']';
}

// ---- GPU -----------------------------------------------------------------
// CSV split with RFC 4180 quoting: a field wrapped in "..." may contain commas, and ""
// inside it is one literal quote. nvidia-smi quotes exactly the fields that need it, and a
// GPU name is the one field where vendor strings really do carry commas. Audit fix (A):
// the caller now requires EXACTLY the queried column count — the previous `size() < 7`
// guard let a comma inside an unquoted name shift all six numeric fields left (wrong
// numbers that still looked plausible). Dropping the row is the honest outcome.
std::vector<std::string> csv_fields(const std::string& line) {
  std::vector<std::string> out;
  std::string cur;
  bool quoted = false;
  for (std::size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (quoted) {
      if (c == '"') {
        if (i + 1 < line.size() && line[i + 1] == '"') { // "" -> literal quote
          cur += '"';
          ++i;
        } else {
          quoted = false;
        }
      } else {
        cur += c;
      }
    } else if (c == '"') {
      quoted = true; // a quote that opens a field; unterminated ends at EOL
    } else if (c == ',') {
      out.push_back(cur);
      cur.clear();
    } else {
      cur += c;
    }
  }
  out.push_back(cur); // last field, empty or not
  return out;
}

// ---- GPU clocks and board power (P13-A) -------------------------------------------------
// amdgpu publishes the live clocks as <dev>/hwmon/hwmonN/freqN_input, with freqN_label
// saying which is which ("sclk" = graphics, "mclk" = memory). The UNIT of those files is not
// fixed across kernels, and that is the one trap here worth writing down: on this box's
// 7.3.0-11 freq1_input reads 225000000 while pp_dpm_sclk marks the active level at 225Mhz —
// i.e. hertz — and other kernels report megahertz for the same file. Normalizing by magnitude
// is exact rather than a guess, because the ranges cannot overlap: no GPU clock runs below
// 1 MHz, and none reaches 1e6 MHz (= 1 THz). So a raw value at or above 1e6 can only be
// hertz and a raw value below it can only be megahertz, and both spellings land on the same
// number. A missing, empty or non-positive file stays unobserved.
std::optional<long long> gpu_clk_mhz(const std::optional<double>& raw) {
  if (!raw || !std::isfinite(*raw) || *raw < 1.0)
    return std::nullopt;
  const double mhz = *raw >= 1e6 ? *raw / 1e6 : *raw;
  if (mhz < 1.0)
    return std::nullopt;
  return std::llround(mhz);
}

// pp_dpm_sclk / pp_dpm_mclk list the clock levels the driver will run at, one per line, as
// "0: 225Mhz *" — the star marks the level in effect, and other kernels append "(disabled)"
// to levels they will not enter. The unit is spelled out in the text, so the magnitude rule
// above is not needed here. The highest advertised level is the maximum the driver says this
// card can reach; measured on the NUC as 1190 MHz (sclk, 8 levels) and 800 MHz (mclk, 3
// levels), read as yonneh with no sudo. No level parsing is unobserved, never 0.
std::optional<long long> dpm_max_mhz(const std::string& text) {
  std::optional<long long> best;
  for (const std::string& tok : split_ws(text)) {
    if (tok.size() < 4)
      continue;
    const std::string unit = tok.substr(tok.size() - 3);
    if (unit != "Mhz" && unit != "MHz" && unit != "mhz")
      continue;
    const std::string digits = tok.substr(0, tok.size() - 3);
    if (!all_digits(digits))
      continue;
    const auto v = num(digits);
    if (!v || *v < 1.0)
      continue;
    const long long mhz = std::llround(*v);
    if (!best || mhz > *best)
      best = mhz;
  }
  return best;
}

// Board power, in watts. amdgpu publishes the instantaneous draw as power1_input and the
// enforced limit as power1_cap; the kernel ABI spells BOTH microWatts, and this card agrees:
// power1_input 5008000 = 5.0 W on an idle Vega M (label "PPT", package power tracking) and
// power1_cap 75000000 = 75.0 W. The same magnitude trap the clocks had exists here too — a
// milliwatt driver reporting the same power would say 5008 — and the ranges again cannot
// overlap for anything that is a real GPU reading: 1 W to 700 W is 1e6..7e8 in microWatts and
// 1e3..7e5 in milliwatts. So a raw value at or above 1e6 can only be microWatts and one at or
// above 1e3 (but below 1e6) can only be milliwatts. Below 1e3 the two candidate units differ
// by less than a watt, which is the only decimal this field is printed with, so the documented
// microWatt reading is kept rather than guessed against. Non-finite and negative values are
// placeholders, not readings, and stay unobserved; a genuine 0 stays 0.0.
std::optional<double> gpu_power_w(const std::optional<double>& raw) {
  if (!raw || !std::isfinite(*raw) || *raw < 0.0)
    return std::nullopt;
  if (*raw >= 1e6)
    return *raw / 1e6; // microWatts (the documented unit)
  if (*raw >= 1e3)
    return *raw / 1e3; // milliwatts, defensively
  return *raw / 1e6;   // sub-watt microWatt reading
}

// The clock, fan-RPM and power fields of one amdgpu card, collected in a SEPARATE pass over
// <dev>/hwmon so the existing amd_hwmon() (die temperature + fan_pct) is not touched at all:
// two independent scans of a dozen small files, once per tick, is worth the isolation.
// The label decides which clock is which, with a stem fallback (freq1 -> sclk, freq2 -> mclk)
// for a kernel shipping freq*_input without freq*_label — the same preference order
// amd_hwmon() uses for the die temperature when nothing is labelled "edge".
struct AmdExtraVals {
  std::optional<double> sclk_raw, mclk_raw;       // raw sysfs units; see gpu_clk_mhz
  std::optional<double> power_raw, power_cap_raw; // raw sysfs units; see gpu_power_w
  std::optional<long long> fan_rpm;
};

void amd_hwmon_extra(const std::string& dev, AmdExtraVals& out) {
  const std::string base = dev + "/hwmon";
  std::optional<double> sclk, sclk_fb, mclk, mclk_fb, fan_best, power, cap;
  each_name(base, [&](const std::string& hm_name) {
    const std::string hm = base + "/" + hm_name;
    each_name(hm, [&](const std::string& fn) {
      // powerN_cap beside powerN_input: the limit in effect. The exact suffix matters —
      // power1_cap_min is literally 0 on this card and _max/_default are the settable range,
      // not what the driver is enforcing. Highest of several caps, if a card has several.
      if (fn.starts_with("power") && fn.ends_with("_cap")) {
        const auto v = read_num_file(hm + "/" + fn);
        if (v && (!cap || *v > *cap))
          cap = v;
        return;
      }
      if (!fn.ends_with("_input"))
        return;
      const std::string stem = fn.substr(0, fn.size() - 6); // "freq1", "fan1", "power1", ...
      const auto val = read_num_file(hm + "/" + fn);
      if (!val)
        return; // an EBUSY GPU sensor reads as unobserved, which is what it is
      if (fn.starts_with("freq")) {
        const std::string label = trim(slurp((hm + "/" + stem + "_label").c_str()));
        if (label == "sclk") {
          if (!sclk || *val > *sclk)
            sclk = val;
        } else if (label == "mclk") {
          if (!mclk || *val > *mclk)
            mclk = val;
        } else if (stem == "freq1" && !sclk_fb) {
          sclk_fb = val;
        } else if (stem == "freq2" && !mclk_fb) {
          mclk_fb = val;
        }
      } else if (fn.starts_with("power")) {
        // Highest single sensor, NEVER summed: a card that names a package sensor and its
        // child rails would otherwise be counted twice, and an overstated wattage is the
        // kind of plausible-wrong number this probe's honesty law refuses.
        if (!power || *val > *power)
          power = val;
      } else if (fn.starts_with("fan")) {
        // The fastest fan on the card answers "is anything spinning", which is the same
        // preference fan_pct() already shows by taking the best-normalized one.
        if (!fan_best || *val > *fan_best)
          fan_best = val;
      }
    });
  });
  out.sclk_raw = sclk ? sclk : sclk_fb;
  out.mclk_raw = mclk ? mclk : mclk_fb;
  out.power_raw = power;
  out.power_cap_raw = cap;
  // 0 RPM is kept: a fan that reports zero is a stopped fan, which is a measurement. A
  // negative (a driver placeholder) is not, and is left unobserved like every other -1.
  if (fan_best && *fan_best >= 0.0)
    out.fan_rpm = std::llround(*fan_best);
}

bool gpu_nvidia(std::vector<std::string>& rows) {
  FILE* p = popen("nvidia-smi --query-gpu=name,utilization.gpu,memory.used,memory.total,"
                  "temperature.gpu,power.draw,fan.speed --format=csv,noheader,nounits",
                  "r");
  if (p == nullptr)
    return false;
  std::string all;
  char buf[512];
  while (std::fgets(buf, sizeof buf, p) != nullptr)
    all += buf;
  (void)pclose(p); // status ignored: empty output already means "no nvidia path here"
  bool any = false;
  for (const std::string& line : split(all, '\n')) {
    if (trim(line).empty())
      continue;
    const std::vector<std::string> f = csv_fields(line);
    // Exactly 7 fields = the 7 columns queried above. Anything else is a row we cannot
    // account for (a stray comma, a truncated line, a different nvidia-smi dialect):
    // unobserved. Six numbers onto six wrong meanings is not shipped.
    if (f.size() != 7)
      continue;
    std::string o = "{";
    bool g = true; // first key of this object: no leading comma
    kv_s(o, g, "name", trim(f[0]));
    kv_i(o, g, "util_pct", iv(f[1]));
    kv_i(o, g, "mem_used_mib", iv(f[2]));
    kv_i(o, g, "mem_total_mib", iv(f[3]));
    kv_i(o, g, "temp_c", iv(f[4], true));
    kv_d<1>(o, g, "power_w", dv(f[5]));
    kv_i(o, g, "fan_pct", iv(f[6]));
    kv_s(o, g, "source", "nvidia-smi");
    o += '}';
    rows.push_back(std::move(o));
    any = true;
  }
  return any;
}

// One pass over <dev>/hwmon/* fills both AMD fields: the die temperature (preferring the
// sensor labelled "edge", else temp1_input) and the fan percent — the latter only where a
// matching fanN_max exists, because a bare fan1_input is an RPM count, not a percent.
void amd_hwmon(const std::string& dev, std::optional<double>& temp_c,
               std::optional<long long>& fan_pct) {
  const std::string base = dev + "/hwmon";
  std::optional<double> edge, fallback, fan_best;
  each_name(base, [&](const std::string& hm_name) {
    const std::string hm = base + "/" + hm_name;
    each_name(hm, [&](const std::string& fn) {
      if (!fn.ends_with("_input"))
        return;
      const std::string stem = fn.substr(0, fn.size() - 6); // "temp1", "fan1", ...
      const auto val = read_num_file(hm + "/" + fn);
      if (!val)
        return;
      if (fn.starts_with("temp")) {
        const std::string label = trim(slurp((hm + "/" + stem + "_label").c_str()));
        if (label.find("edge") != std::string::npos) {
          if (!edge || *val > *edge)
            edge = val;
        } else if (stem == "temp1" && !fallback) {
          fallback = val;
        }
      } else if (fn.starts_with("fan")) {
        if (const auto maxv = read_num_file(hm + "/" + stem + "_max"); maxv && *maxv > 0) {
          const double pct = *val * 100.0 / *maxv;
          if (!fan_best || pct > *fan_best)
            fan_best = pct;
        }
      }
    });
  });
  const std::optional<double> pick = edge ? edge : fallback;
  if (pick)
    temp_c = *pick / 1000.0;
  if (fan_best)
    fan_pct = std::llround(*fan_best);
}

std::string amd_driver_name(const std::string& dev) {
  for (const std::string& line : split(slurp((dev + "/uevent").c_str()), '\n')) {
    if (line.starts_with("DRIVER=")) {
      const std::string v = trim(line.substr(7));
      if (!v.empty())
        return v;
    }
  }
  return "amd";
}

bool gpu_amd(std::vector<std::string>& rows) {
  bool any = false;
  each_name("/sys/class/drm", [&](const std::string& card) {
    if (!card.starts_with("card") || !all_digits(card.substr(4)))
      return; // cardN only
    const std::string dev = "/sys/class/drm/" + card + "/device";
    const auto busy = read_num_file(dev + "/gpu_busy_percent");
    const auto vram_used = read_num_file(dev + "/mem_info_vram_used");
    const auto vram_total = read_num_file(dev + "/mem_info_vram_total");
    std::optional<double> temp_c;
    std::optional<long long> fan_pct;
    amd_hwmon(dev, temp_c, fan_pct);
    // P13-A: clocks, fan RPM and board power, collected in their own pass (amd_hwmon_extra).
    // Taken BEFORE the row is assembled because "power_w" — an existing key — now reads from
    // here.
    AmdExtraVals ex;
    amd_hwmon_extra(dev, ex);
    if (!busy && !vram_used && !temp_c)
      return; // nothing observable on this card
    std::string o = "{";
    bool g = true; // first key of this object: no leading comma
    kv_s(o, g, "name", amd_driver_name(dev));
    kv_i(o, g, "util_pct", scaled(busy, 1.0));
    kv_i(o, g, "mem_used_mib", scaled(vram_used, 1048576.0)); // bytes -> MiB
    kv_i(o, g, "mem_total_mib", scaled(vram_total, 1048576.0));
    kv_i(o, g, "temp_c", scaled(temp_c, 1.0));
    // AMENDED BY RULING (see the file header block). This line used to read
    //     kv_d<1>(o, g, "power_w", std::nullopt);  // not reliably exposed: unobserved, not 0
    // — written against this box's documentation, which is now obsolete on 7.3.0-11: the
    // sensor answers (power1_input, label "PPT"), 5.0 W idle as yonneh. Key, position and
    // type are untouched; only the source changed, and this is the ONLY such change in the
    // pack because it is the only existing field whose source was measured live. Still null
    // when the read fails, and a printed 0 here is the card's own answer, not a filler.
    kv_d<1>(o, g, "power_w", gpu_power_w(ex.power_raw));
    kv_i(o, g, "fan_pct", fan_pct);
    kv_s(o, g, "source", "amd-sysfs");
    // P13-A, appended after "source" so every existing byte of the row above is unchanged.
    // Null for whatever this card does not expose — on the NUC the two clock pairs and both
    // power fields are numbers, and fan_rpm stays null because no fan sensor exists there.
    kv_i(o, g, "clock_mhz", gpu_clk_mhz(ex.sclk_raw));
    kv_i(o, g, "clock_max_mhz", dpm_max_mhz(slurp((dev + "/pp_dpm_sclk").c_str())));
    kv_i(o, g, "mem_clock_mhz", gpu_clk_mhz(ex.mclk_raw));
    kv_i(o, g, "mem_clock_max_mhz", dpm_max_mhz(slurp((dev + "/pp_dpm_mclk").c_str())));
    kv_i(o, g, "fan_rpm", ex.fan_rpm);
    // The limit next to the draw, so the card reads "5.0 W max 75.0 W" as the serve hosts'
    // cards do. A cap of 0 is not a limit — power1_cap_min on this very card is 0, so a zero
    // here would be a flattering number rather than a ceiling: unobserved instead.
    std::optional<double> cap_w;
    if (ex.power_cap_raw && *ex.power_cap_raw > 0.0)
      cap_w = gpu_power_w(ex.power_cap_raw);
    kv_d<1>(o, g, "power_max_w", cap_w);
    o += '}';
    rows.push_back(std::move(o));
    any = true;
  });
  return any;
}

void probe_gpu(std::string& out) {
  std::vector<std::string> rows;
  if (!gpu_nvidia(rows))
    gpu_amd(rows); // nvidia first, AMD sysfs fallback, else []
  out = "[";
  for (std::size_t i = 0; i < rows.size(); ++i) {
    if (i)
      out += ',';
    out += rows[i];
  }
  out += ']';
}

// ---- assembly ------------------------------------------------------------
// Same key set as run(), same order, all-unobserved: schema-valid so a consumer that
// reaches for "cpu_model" after a crash path still finds the key (null) — and hostname
// carries its documented "unknown" sentinel, because that field has no null spelling.
// The MODULE 2c keys need no entry here, and that is a check, not an oversight: every one of
// them lives inside a disk/net/gpu ELEMENT, and the three arrays here are empty, so there is
// no element to carry them. Had any 2c key been top-level, this line would have to grow with
// it and the "same key set as run()" invariant would be broken the moment it did not.
std::string null_line() {
  return "{\"up_s\":null,\"load_pct\":null,\"clock_mhz\":null,\"temp_c\":null,"
         "\"power_w\":null,\"mem\":{\"used_gib\":null,\"total_gib\":null,"
         "\"swap_used_gib\":null},\"disk\":[],\"net\":[],\"gpu\":[],"
         "\"cpu_model\":null,\"cpu_cores\":null,\"hostname\":\"unknown\"}";
}

// The sample window's sleep-and-clock, named once each. run() never executes on
// Windows (docs: collector.cpp:453 refuses a windows probe), but this TU must
// still compile for the suite's Windows pins; the window keeps its Windows names
// there and dt stays a measured sleep, never a guessed one.
#ifdef _WIN32
inline void window_sleep_500ms() { ::Sleep(500); }
inline long long window_now_ms() { return static_cast<long long>(::GetTickCount64()); }
#else
inline void window_sleep_500ms() {
  const struct timespec half = {0, 500000000L};
  nanosleep(&half, nullptr);
}
inline long long window_now_ms() {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<long long>(t.tv_sec) * 1000 + t.tv_nsec / 1000000;
}
#endif

int run() {
  std::setlocale(LC_NUMERIC, "C"); // "." decimal separator whatever the remote locale is

  const auto up_s = guarded(probe_up_s);
  const auto load_pct = guarded(probe_load_pct);
  const auto clock_mhz = guarded(probe_clock_mhz);
  const auto temp_c = guarded(probe_cpu_temp_c);
  const auto cpu_model = guarded(probe_cpu_model);
  const auto cpu_cores = guarded(probe_cpu_cores);
  std::string host_name = "unknown";
  try {
    host_name = probe_hostname();
  } catch (...) {
    host_name = "unknown";
  }
  MemVals mv; // partial results are useful: each field stays null until observed
  try {
    mv = probe_mem();
  } catch (...) {
  }

  // One shared ~500 ms window feeds BOTH the net rate and the RAPL energy delta, so a probe
  // that runs every interval_s=2s costs half a second, not two.
  std::optional<double> power_w = guarded(probe_power_now);
  std::optional<double> rapl_a, rapl_b;
  std::vector<NetSample> na, nb;
  std::vector<DiskSample> da, db; // P13-A: sampled around the same window as na/nb
  double dt = 0.0;
  if (!power_w)
    rapl_a = guarded(rapl_uj_sum);
  try {
    na = net_sample();
    da = disk_sample();
    // The plain POSIX call, NOT fleet::net::clock_gettime: this TU is one self-contained
    // program (header law above; it is copied onto hosts alone, so it links no fleet object
    // — Makefile:150-152). The fleet:: qualification was a porting slip: gcc answered
    // "'fleet' has not been declared" here and at the t1 read below. _GNU_SOURCE (:81-83)
    // plus <ctime> (:90) is exactly what makes ::clock_gettime and CLOCK_MONOTONIC visible,
    // the same mechanism the file already relies on for nanosleep (:1106) and popen.
    // The two calls live in window_now_ms/window_sleep_500ms above so the Windows
    // compile road measures the same half-second with its own names.
    const long long w0 = window_now_ms();
    window_sleep_500ms();
    const long long w1 = window_now_ms();
    dt = static_cast<double>(w1 - w0) / 1000.0;
    nb = net_sample();
    db = disk_sample();
    if (rapl_a)
      rapl_b = guarded(rapl_uj_sum);
  } catch (...) {
    na.clear();
    nb.clear();
    da.clear();
    db.clear();
    rapl_b.reset();
    dt = 0.0;
  }
  if (!power_w && rapl_a && rapl_b && dt > 0.0) {
    const double duj = *rapl_b - *rapl_a; // negative => counter wrapped: stay null
    if (duj >= 0.0)
      power_w = duj / 1e6 / dt; // uJ/s = uW -> W
  }

  std::string disk, net, gpu;
  build_array(disk, [&](std::string& s) { probe_disk(da, db, dt, s); });
  build_array(net, [&](std::string& s) { probe_net(na, nb, dt, s); });
  build_array(gpu, probe_gpu);

  std::string o;
  o.reserve(4096);
  bool first = true;
  o += '{';
  kv_i(o, first, "up_s", up_s);
  kv_d<1>(o, first, "load_pct", load_pct);
  kv_i(o, first, "clock_mhz", clock_mhz);
  kv_d<1>(o, first, "temp_c", temp_c);
  kv_d<1>(o, first, "power_w", power_w);
  std::string mem = "{";
  bool mf = true;
  kv_d<1>(mem, mf, "used_gib", mv.used_gib);
  kv_d<1>(mem, mf, "total_gib", mv.total_gib);
  kv_d<1>(mem, mf, "swap_used_gib", mv.swap_used_gib);
  mem += '}';
  kv_raw(o, first, "mem", mem);
  kv_raw(o, first, "disk", disk);
  kv_raw(o, first, "net", net);
  kv_raw(o, first, "gpu", gpu);
  // The three board keys are appended LAST (see the header block): every earlier byte of
  // the line is unchanged, so a consumer that reads by key name cannot notice the growth.
  kv_os(o, first, "cpu_model", cpu_model);
  kv_i(o, first, "cpu_cores", cpu_cores); // wire number is >= 1 by construction
  kv_s(o, first, "hostname", host_name);
  o += "}\n";

  std::fwrite(o.data(), 1, o.size(), stdout); // one write: the line is all or nothing
  std::fflush(stdout);
  return 0;
}

} // namespace

// A WEAK main(), and the weakness is load-bearing in exactly one direction. The standalone
// build (`g++ -o fleet-probe src/probe/probe.cpp`, Makefile:$(PROBE)) is then the only TU that
// defines main at all, so the weak definition is the entry point and the binary a remote host
// runs is the same program it always was. The reason for the attribute is the test TU
// (src/tests/test_probe.cpp): it includes this file to test the collectors above directly, and
// the suite already owns a strong main() in src/core/test.cpp — two strong mains and ld fails,
// so the probe could never be in the suite. Weak loses to strong at link time, and the suite
// keeps its harness.
__attribute__((weak)) int main() {
  try {
    return run();
  } catch (...) {
    std::fputs((null_line() + "\n").c_str(), stdout); // schema-valid, all unobserved
    std::fflush(stdout);
    return 0;
  }
}
