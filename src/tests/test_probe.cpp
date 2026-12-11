// P13-A tests — the fleet-probe collectors, in the suite. Suite name: "probe".
//
// WHY THIS FILE INCLUDES A .cpp (the unusual part, and the reason it is not a link error):
// fleet-probe is one self-contained translation unit whose collectors all have internal
// linkage (anonymous namespace, probe.cpp:46), and the Makefile deliberately keeps it out of
// every fleet-test input list — so until now none of it was covered by anything. The only way
// to call those functions from a case is to make them part of this TU, which is what the
// #include below does. The collision that creates — two mains, probe.cpp's and the harness's —
// is settled by probe.cpp's main() being WEAK (see the comment there): the harness's strong
// main wins at link time, and the standalone `make probe` binary is unaffected because it is
// the only TU defining main there. probe.cpp itself is byte-identical apart from that one
// attribute, so what the remote hosts run and what is tested here are the same code.
//
// WHY THE GUARDS ARE NOW PER-CASE (was one #ifdef __linux__ over the whole file):
// this probe DOES have a Windows build (commit d5c690d added the six _WIN32 collector
// branches, and make-x1.ps1 'probe' links fleet-probe.exe here), so a whole-file Linux
// guard meant the Windows binary shipped with ZERO regression coverage and the suite's
// case count quietly claimed to validate something it never compiled. Now: a case runs
// wherever its ASSERTION can hold. The pure parsers and rate math (gpu_clk_mhz, dpm_max,
// gpu_power_w, csv_fields, sect_rate, disk_find, iv, null_line, the collector's
// named-path read) run on both platforms; the six Windows collectors are driven directly
// by the win_* cases below; and only the three cases whose fixture IS a /proc or /sys
// path stay under __linux__ — each with a Windows twin that asserts the same law against
// the equivalent Windows fixture.
//
// DISCIPLINE: nothing here pins a measured box value. Counts of mounts, interfaces, cards and
// clock frequencies are whatever the box says; what is pinned is SHAPE (a key is present, of
// the right kind) and the honesty LAW (an unobservable thing is null, never 0 and never -1).
// The unmeasurable paths are constructed rather than waited for: a directory with no hwmon
// under it, an interface that cannot exist, a device with no diskstats row.
//
// SCOPE AMENDMENT (ruling 2026-12-02): the AMD row's existing "power_w" now carries a reading
// (power1_input, microWatts) and a new "power_max_w" comes from power1_cap. That is the ONE
// existing field this pack changes at source, granted because the sensor was measured live on
// the box; `amd_gpu_rows_carry_the_full_key_set_in_order` is the guard that power_w stayed in
// its original position in the row while doing it.

#include "../probe/probe.cpp"  // the TU under test; its internals are otherwise unreachable

#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/json.hpp"       // fleet::Json — the strict parser the collector also uses
#include "core/test.hpp"
#include "servers/collector.hpp"  // col::merge_probe_json — the consumer of what we emit

namespace {

namespace col = fleet::collector;
using fleet::Json;

// Re-parse a fragment with the project's STRICT parser (json.hpp:55-56 rejects invalid UTF-8,
// trailing garbage and NaN), i.e. exactly what the collector would do with it. Fails the case
// with the parser's own message rather than a bare false, so a break says why.
Json must_parse(const std::string& text) {
  Json::ParseErr err;
  auto v = Json::parse(text, &err);
  if (!v.has_value()) {
    throw fleet::AssertionFail(std::string(__FILE__) + ":" + std::to_string(__LINE__) +
                               ": not strict JSON at offset " + std::to_string(err.offset) +
                               ": " + err.message + " — in: " + text);
  }
  return std::move(*v);
}

// ---- gpu clocks ----------------------------------------------------------
// The one real trap in this area: amdgpu's freq*_input unit is not fixed across kernels. On
// this box's 7.3.0-11 it reads hertz (225000000 while pp_dpm_sclk marks 225Mhz active). Both
// spellings must land on the same MHz, and the split is only legitimate because the ranges
// cannot overlap — so the boundary itself is part of the test.
FLEET_CASE(probe, gpu_clk_mhz_accepts_both_unit_spellings) {
  // hertz, as this kernel reports them
  FLEET_CHECK_EQ(gpu_clk_mhz(225000000.0).value_or(-1), 225LL);
  FLEET_CHECK_EQ(gpu_clk_mhz(1165000000.0).value_or(-1), 1165LL);
  FLEET_CHECK_EQ(gpu_clk_mhz(800000000.0).value_or(-1), 800LL);
  // megahertz, as other kernels report them
  FLEET_CHECK_EQ(gpu_clk_mhz(225.0).value_or(-1), 225LL);
  FLEET_CHECK_EQ(gpu_clk_mhz(1190.0).value_or(-1), 1190LL);
  FLEET_CHECK_EQ(gpu_clk_mhz(800.0).value_or(-1), 800LL);
  // the two spellings of one clock agree, which is the whole claim
  FLEET_CHECK(gpu_clk_mhz(1190000000.0) == gpu_clk_mhz(1190.0));
  // still megahertz just under the threshold, still hertz just over it
  FLEET_CHECK_EQ(gpu_clk_mhz(999999.0).value_or(-1), 999999LL);
  FLEET_CHECK_EQ(gpu_clk_mhz(1000000.0).value_or(-1), 1LL);
}

FLEET_CASE(probe, gpu_clk_mhz_never_invents_a_clock) {
  FLEET_CHECK(!gpu_clk_mhz(std::nullopt));       // no file, no reading
  FLEET_CHECK(!gpu_clk_mhz(0.0));                // 0 is not a clock
  FLEET_CHECK(!gpu_clk_mhz(-1.0));               // a vendor placeholder, never a speed
  FLEET_CHECK(!gpu_clk_mhz(0.5));                // under 1 MHz: not a GPU clock
  FLEET_CHECK(!gpu_clk_mhz(std::numeric_limits<double>::infinity()));
  FLEET_CHECK(!gpu_clk_mhz(std::nan("p13")));    // "[N/A]" paths land here
}

// pp_dpm_sclk / pp_dpm_mclk: the level table. The two fixtures below are the NUC's own text
// (read as yonneh, no sudo) — 8 sclk levels, star on the active one, and 3 mclk levels.
FLEET_CASE(probe, dpm_max_is_the_highest_advertised_level) {
  const std::string sclk =
      "0: 225Mhz *\n1: 400Mhz \n2: 535Mhz \n3: 715Mhz \n4: 960Mhz \n"
      "5: 1080Mhz \n6: 1140Mhz \n7: 1190Mhz \n";
  const std::string mclk = "0: 300Mhz *\n1: 500Mhz \n2: 800Mhz \n";
  FLEET_CHECK_EQ(dpm_max_mhz(sclk).value_or(-1), 1190LL);
  FLEET_CHECK_EQ(dpm_max_mhz(mclk).value_or(-1), 800LL);
  // the star marks what is IN EFFECT, and the max does not follow it
  const std::string parked = "0: 225Mhz *\n1: 1190Mhz \n";
  FLEET_CHECK_EQ(dpm_max_mhz(parked).value_or(-1), 1190LL);
  // a kernel that annotates levels it will not enter still reports its ceiling
  FLEET_CHECK_EQ(dpm_max_mhz("0: 225Mhz *\n1: 1190Mhz (disabled)\n").value_or(-1), 1190LL);
  // upper-case unit spelling, which other drivers use
  FLEET_CHECK_EQ(dpm_max_mhz("0: 1750MHz\n1: 1600MHz\n").value_or(-1), 1750LL);
}

FLEET_CASE(probe, dpm_max_garbage_is_unobserved) {
  FLEET_CHECK(!dpm_max_mhz(""));                       // file unreadable -> empty
  FLEET_CHECK(!dpm_max_mhz("auto\n"));                 // a state file, not a level table
  FLEET_CHECK(!dpm_max_mhz("0: abcMhz\n"));            // no number where the number goes
  FLEET_CHECK(!dpm_max_mhz("-5Mhz\n"));                // negative: rejected, never emitted
  FLEET_CHECK(!dpm_max_mhz("0: Mhz\n"));               // unit with no digits
  FLEET_CHECK(!dpm_max_mhz("level 1190\n"));           // digits with no unit: not a clock
  FLEET_CHECK(!dpm_max_mhz("0: 0Mhz\n"));              // 0 MHz is not a ceiling
}

// Board power carries the same unit question as the clocks, and the same exact-range answer:
// 1 W..700 W is 1e6..7e8 microWatts and 1e3..7e5 milliwatts, so the bands cannot collide.
// The reference readings are the NUC's own: power1_input 5008000 (= 5.0 W idle, label "PPT")
// and power1_cap 75000000 (= the 75.0 W limit in effect).
FLEET_CASE(probe, gpu_power_w_accepts_micro_and_milliwatts) {
  // microWatts — the documented ABI unit and what this card actually answers
  FLEET_CHECK_EQ(gpu_power_w(5000000.0).value_or(-1.0), 5.0);
  FLEET_CHECK_EQ(gpu_power_w(75000000.0).value_or(-1.0), 75.0);
  FLEET_CHECK_EQ(gpu_power_w(250000000.0).value_or(-1.0), 250.0);
  // milliwatts — the spelling the defensive band exists for
  FLEET_CHECK_EQ(gpu_power_w(5000.0).value_or(-1.0), 5.0);
  FLEET_CHECK_EQ(gpu_power_w(65000.0).value_or(-1.0), 65.0);
  FLEET_CHECK_EQ(gpu_power_w(700000.0).value_or(-1.0), 700.0);
  // the two spellings of one reading agree; that is the whole claim the band buys
  const auto uw = gpu_power_w(5008000.0);
  const auto mw = gpu_power_w(5008.0);
  FLEET_CHECK(uw.has_value() && mw.has_value());
  if (uw && mw) FLEET_CHECK(std::abs(*uw - *mw) < 1e-9);
  // the band boundaries themselves. 999999 is read as 999.999 W, NOT divided again: a
  // nonsensical ceiling stays visible on the card instead of being quietly "fixed" into a
  // plausible number nobody measured.
  FLEET_CHECK_EQ(gpu_power_w(1000000.0).value_or(-1.0), 1.0);
  FLEET_CHECK_EQ(gpu_power_w(1000.0).value_or(-1.0), 1.0);
  const auto just_under = gpu_power_w(999999.0);
  FLEET_CHECK(just_under.has_value());
  if (just_under) FLEET_CHECK(std::abs(*just_under - 999.999) < 1e-6);
  // below 1e3 the candidate units differ by under a watt — the one decimal this field prints —
  // so the documented microWatt reading is kept rather than a second guess being layered on
  const auto sub_watt = gpu_power_w(500.0);
  FLEET_CHECK(sub_watt.has_value());
  if (sub_watt) FLEET_CHECK(std::abs(*sub_watt - 0.0005) < 1e-9);
}

FLEET_CASE(probe, gpu_power_w_never_invents_a_reading) {
  FLEET_CHECK(!gpu_power_w(std::nullopt));  // no power1_input here: this is the null case
  FLEET_CHECK(!gpu_power_w(-1.0));          // a placeholder, never a wattage
  FLEET_CHECK(!gpu_power_w(std::numeric_limits<double>::infinity()));
  FLEET_CHECK(!gpu_power_w(std::nan("p13")));
  // 0 is deliberately NOT rejected: a card that answers 0 W answered. What the honesty law
  // forbids is US printing 0 because the read failed, and that case is the nullopt above.
  const auto zero = gpu_power_w(0.0);
  FLEET_CHECK(zero.has_value());
  FLEET_CHECK_EQ(zero.value_or(-1.0), 0.0);
}

#ifdef __linux__  // these two fixtures ARE /sys and /proc paths — no Windows equivalent here
// The AMD hwmon walk, on the unmeasurable path — constructed, no fake sysfs tree needed: any
// directory without an hwmon child under it is exactly what a card that exposes nothing looks
// like to this code. /proc/self really exists and really has no hwmon child on Linux.
FLEET_CASE(probe, amd_hwmon_extra_without_sensors_is_all_null) {
  AmdExtraVals a;
  amd_hwmon_extra("/nonexistent_fleet_p13_card0", a);
  FLEET_CHECK(!a.sclk_raw);
  FLEET_CHECK(!a.mclk_raw);
  FLEET_CHECK(!a.power_raw);
  FLEET_CHECK(!a.power_cap_raw);
  FLEET_CHECK(!a.fan_rpm);

  AmdExtraVals b;
  amd_hwmon_extra("/proc/self", b);  // exists, has no hwmon/ under it
  FLEET_CHECK(!b.sclk_raw);
  FLEET_CHECK(!b.mclk_raw);
  FLEET_CHECK(!b.power_raw);
  FLEET_CHECK(!b.power_cap_raw);
  FLEET_CHECK(!b.fan_rpm);
  // and every unobserved raw stays unobserved through its converter — the nulls are not
  // manufactured by the conversion layer either
  FLEET_CHECK(!gpu_clk_mhz(b.sclk_raw));
  FLEET_CHECK(!gpu_clk_mhz(b.mclk_raw));
  FLEET_CHECK(!gpu_power_w(b.power_raw));
  FLEET_CHECK(!gpu_power_w(b.power_cap_raw));
}

// The whole AMD row, end to end — the only case that runs gpu_amd() itself, on whatever card
// the box has. It pins the SHAPE the entire additive argument rests on: fourteen keys, in this
// order, with "power_w" STILL in its original position between temp_c and fan_pct after the
// ruling let it carry a reading. No box value is pinned — a card that exposes nothing for a
// field shows null in that slot, never a row of a different shape, and a box with no observable
// card shows no row at all.
FLEET_CASE(probe, amd_gpu_rows_carry_the_full_key_set_in_order) {
  std::vector<std::string> rendered;
  const bool any = gpu_amd(rendered);
  const char* const kGpuOrder[] = {"name",        "util_pct",         "mem_used_mib",
                                   "mem_total_mib", "temp_c",         "power_w",
                                   "fan_pct",     "source",           "clock_mhz",
                                   "clock_max_mhz", "mem_clock_mhz",  "mem_clock_max_mhz",
                                   "fan_rpm",     "power_max_w"};
  for (const std::string& text : rendered) {
    const Json row = must_parse(text);  // strict parser, same one the collector uses
    FLEET_CHECK(row.is_object());
    FLEET_CHECK_EQ(row.size(), 14u);
    const auto& members = row.members();
    FLEET_CHECK_EQ(members.size(), sizeof kGpuOrder / sizeof kGpuOrder[0]);
    for (std::size_t i = 0; i < members.size(); ++i) {
      FLEET_CHECK_EQ(members[i].key, std::string(kGpuOrder[i]));
    }
    FLEET_CHECK_EQ(row.find("source")->as_string(), std::string("amd-sysfs"));
    // the source label is amd-sysfs, so this is the row the P13-A path produced — and the
    // fields the ruling filled are present whether or not this particular card answers them
    FLEET_CHECK(row.find("power_w") != nullptr);
    FLEET_CHECK(row.find("power_max_w") != nullptr);
  }
  // consistent: no observable card means nothing emitted, never a row of zeros
  if (!any) FLEET_CHECK(rendered.empty());
}
#endif  // __linux__

// ---- net link speed ------------------------------------------------------
FLEET_CASE(probe, link_mbps_absent_iface_is_unobserved) {
  FLEET_CHECK(!probe_link_mbps("p13noabsentif0"));            // no such interface
  FLEET_CHECK(!probe_link_mbps("../../etc/passwd"));          // the slash guard: never a path
  FLEET_CHECK(!probe_link_mbps(""));                          // empty name
  // the law that makes a DOWN link (sysfs answers "-1") a null and not a speed
  FLEET_CHECK(!iv("-1"));
  FLEET_CHECK(!iv(""));
  FLEET_CHECK(!iv("N/A"));
  // and that a real rate passes: eno1 here negotiates 1000 (the hardware doc's figure;
  // the doc file is gone, the figure stands as recorded)
  FLEET_CHECK_EQ(iv("1000").value_or(-1), 1000LL);
}

FLEET_CASE(probe, net_row_carries_link_key_and_stays_strict_json) {
  std::vector<NetSample> a, b;
  a.push_back(NetSample{"p13if0", 1000, 2000});
  b.push_back(NetSample{"p13if0", 1000 + 1048576, 2000 + 524288});
  std::string out;
  probe_net(a, b, 0.5, out);
  const Json rows = must_parse(out);
  FLEET_CHECK(rows.is_array());
  FLEET_CHECK_EQ(rows.size(), 1u);
  const Json& row = rows.as_array().at(0);
  // the three pre-existing keys, unchanged: 1 MiB rx and 0.5 MiB tx over 0.5 s
  FLEET_CHECK_EQ(row.find("if")->as_string(), std::string("p13if0"));
  FLEET_CHECK_EQ(row.find("rx_mibs")->as_double(), 2.0);
  FLEET_CHECK_EQ(row.find("tx_mibs")->as_double(), 1.0);
  // and the P13-A key, last, null because this interface does not exist on any box
  const Json* link = row.find("link_mbps");
  FLEET_CHECK(link != nullptr);
  FLEET_CHECK(link->is_null());
  FLEET_CHECK(out.find("\"link_mbps\":null") != std::string::npos);
  // no row at all when the window was never measured
  std::string empty;
  probe_net(a, b, 0.0, empty);
  FLEET_CHECK_EQ(empty, std::string("[]"));
}

// ---- disk throughput -----------------------------------------------------
FLEET_CASE(probe, disk_rate_math_and_the_backwards_counter_law) {
  // 2048 sectors = 1 MiB read over 0.5 s = 2 MiB/s, exactly representable
  FLEET_CHECK_EQ(sect_rate_mibs(0, 2048, 0.5).value_or(-1.0), 2.0);
  // equal counters are an OBSERVED ZERO (an idle disk is a measurement, not a gap)
  const auto idle = sect_rate_mibs(4096, 4096, 0.5);
  FLEET_CHECK(idle.has_value());
  FLEET_CHECK_EQ(idle.value_or(-1.0), 0.0);
  // a counter that went backwards (device gone and re-added) is unobserved, never negative
  FLEET_CHECK(!sect_rate_mibs(4096, 4095, 0.5));
  // no window, no rate — including the exact zero the catch block leaves behind
  FLEET_CHECK(!sect_rate_mibs(0, 2048, 0.0));
  FLEET_CHECK(!sect_rate_mibs(0, 2048, -1.0));
}

FLEET_CASE(probe, disk_stat_name_maps_kernel_names_and_falls_back) {
  // an unresolvable device falls back to its own basename rather than borrowing another row
  FLEET_CHECK_EQ(disk_stat_name("/definitely/not/a/device/dm-9"), std::string("dm-9"));
  // a real path resolves; what matters is that the result is a basename, no slash in it
  const std::string dev = disk_stat_name("/dev");
  FLEET_CHECK_EQ(dev, std::string("dev"));
  FLEET_CHECK(disk_stat_name("/dev/null").find('/') == std::string::npos);
  // a mapper-style name that is absent here falls back to its basename too — the shape of
  // "/dev/mapper/ubuntu--vg-ubuntu--lv" on a box that has no such LV. Never a slash, so the
  // lookup simply misses and the rate stays null.
  const std::string absent_lv = disk_stat_name("/dev/mapper/fleet-p13-absent-lv");
  FLEET_CHECK_EQ(absent_lv, std::string("fleet-p13-absent-lv"));
  FLEET_CHECK(absent_lv.find('/') == std::string::npos);
}

FLEET_CASE(probe, disk_find_hits_its_own_device_only) {
  std::vector<DiskSample> rows;
  rows.push_back(DiskSample{"nvme0n1p3", 100, 200});
  rows.push_back(DiskSample{"dm-0", 300, 400});
  const DiskSample* hit = disk_find(rows, "dm-0");
  FLEET_CHECK(hit != nullptr);
  if (hit != nullptr) {
    FLEET_CHECK_EQ(hit->rd, 300ULL);      // the whole point of the lookup: right device
    FLEET_CHECK_EQ(hit->wr, 400ULL);
  }
  FLEET_CHECK(disk_find(rows, "nvme0n1") == nullptr);   // the parent disk is NOT the partition
  FLEET_CHECK(disk_find(rows, "") == nullptr);
  FLEET_CHECK(disk_find(std::vector<DiskSample>(), "dm-0") == nullptr);
}

#ifdef __linux__  // the row set comes from /proc/mounts; the Windows twin of this law is the
                  // shape check in the unguarded cases above, so this one stays Linux-only.
FLEET_CASE(probe, disk_rows_carry_rate_keys_even_unsampled) {
  // Both samples empty — the catch-block path — every row must still carry the two new keys,
  // as nulls. The row SET is whatever this box mounts (never pinned); the SHAPE is not.
  std::string out;
  probe_disk(std::vector<DiskSample>(), std::vector<DiskSample>(), 0.5, out);
  const Json rows = must_parse(out);
  FLEET_CHECK(rows.is_array());
  for (const Json& row : rows.as_array()) {
    FLEET_CHECK(row.is_object());
    FLEET_CHECK(row.find("mnt") != nullptr);            // the four pre-existing keys
    FLEET_CHECK(row.find("used_gib") != nullptr);
    FLEET_CHECK(row.find("total_gib") != nullptr);
    FLEET_CHECK(row.find("pct") != nullptr);
    const Json* rd = row.find("rd_mibs");
    const Json* wr = row.find("wr_mibs");
    FLEET_CHECK(rd != nullptr && rd->is_null());        // unsampled -> null, never 0
    FLEET_CHECK(wr != nullptr && wr->is_null());
  }
  // Existing keys first, new keys last, in every row: that ordering is what "additive" buys
  // the reader, so it is pinned per row rather than by looking at the first row on a box that
  // might not mount anything this probe wants.
  const char* const kOrder[] = {"mnt", "used_gib", "total_gib", "pct", "rd_mibs", "wr_mibs"};
  const std::vector<Json>& member_list = rows.as_array();
  for (const Json& row : member_list) {
    const auto& members = row.members();
    FLEET_CHECK_EQ(members.size(), 6u);
    for (std::size_t i = 0; i < members.size() && i < sizeof kOrder / sizeof kOrder[0]; ++i) {
      FLEET_CHECK_EQ(members[i].key, std::string(kOrder[i]));
    }
  }
}

#endif  // __linux__ — the row set needs /proc/mounts

// ---- the nvidia parser, still the audit-fixed one ---------------------------------------
// probe.cpp was hardened so that a row must split into EXACTLY the queried column count (a
// comma inside a GPU name used to shift all six numbers left into wrong meanings). P13-A
// deliberately did NOT widen that query — no Linux+nvidia host exists to measure against —
// so this pins the parser as it stands, and records that widening is a one-line arity change
// at the guard, not a parser change.
FLEET_CASE(probe, csv_fields_quoting_and_arity_are_unchanged) {
  // Every result is bound to a named local first: FLEET_CHECK_EQ takes its operands by
  // reference (test.hpp:51), so a call that returns a container by value would leave the
  // reference ending a chain through a temporary — the -Wdangling-reference the suite already
  // had to fix once (e858d52, "bind reparsed() temp to named local"). Same law, applied here.
  const std::vector<std::string> plain = csv_fields("a,1,2,3,4,5,6");
  FLEET_CHECK_EQ(plain.size(), 7u);
  // a quoted name carrying a comma stays ONE field: 7 columns, not 8
  const std::vector<std::string> quoted =
      csv_fields("\"GeForce RTX 3060, 12GB\",37,1024,12288,61,N/A,45");
  FLEET_CHECK_EQ(quoted.size(), 7u);
  FLEET_CHECK_EQ(quoted.at(0), std::string("GeForce RTX 3060, 12GB"));
  FLEET_CHECK_EQ(quoted.at(5), std::string("N/A"));
  // "" inside a quoted field is one literal quote
  const std::vector<std::string> doubled = csv_fields("\"RTX \"\"3060\"\"\",1,2,3,4,5,6");
  FLEET_CHECK_EQ(doubled.at(0), std::string("RTX \"3060\""));
  // the parser itself is not capped at 7 — so the 7 in gpu_nvidia is the QUERY's arity, and
  // an unmeasured widening of it is what P13-A refused to ship
  const std::vector<std::string> wide = csv_fields("a,b,c,d,e,f,g,h,i,j,k");
  FLEET_CHECK_EQ(wide.size(), 11u);
}

// ---- the all-unobserved line (the crash path the suite never had) -----------------------
// null_line()'s contract is "same key set as run(), same order". P13-A adds no top-level key,
// which is WHY this line did not have to change: every 2c key lives inside a disk/net/gpu
// element, and the arrays here are empty. Pinned, so a future top-level addition fails loudly
// instead of shipping a crash path whose schema differs from the happy path.
FLEET_CASE(probe, null_line_is_strict_json_with_the_documented_keys) {
  const std::string line = null_line();
  const Json doc = must_parse(line);
  FLEET_CHECK(doc.is_object());
  FLEET_CHECK_EQ(doc.size(), 12u);
  const char* const keys[] = {"up_s",     "load_pct",  "clock_mhz", "temp_c",
                              "power_w",  "mem",       "disk",      "net",
                              "gpu",      "cpu_model", "cpu_cores", "hostname"};
  for (const char* k : keys) {
    const Json* v = doc.find(k);
    FLEET_CHECK(v != nullptr);
  }
  for (const char* k : {"disk", "net", "gpu"}) {
    FLEET_CHECK(doc.find(k)->is_array());
    FLEET_CHECK_EQ(doc.find(k)->size(), 0u);
  }
  for (const char* k : {"up_s", "load_pct", "clock_mhz", "temp_c", "power_w", "cpu_model",
                        "cpu_cores"}) {
    FLEET_CHECK(doc.find(k)->is_null());
  }
  // hostname has no null spelling by contract: the sentinel is the string "unknown"
  FLEET_CHECK_EQ(doc.find("hostname")->as_string(), std::string("unknown"));
  // and the mem object carries its three keys as nulls too
  for (const char* k : {"used_gib", "total_gib", "swap_used_gib"}) {
    FLEET_CHECK(doc.find("mem")->find(k) != nullptr);
    FLEET_CHECK(doc.find("mem")->find(k)->is_null());
  }
}

// ---- THE additive-safety proof ---------------------------------------------------------
// P13-A's whole premise is that the collector reads probe JSON by NAMED PATH and never
// enumerates keys (collector.cpp:466-559), so extra keys inside a row are ignored. That was
// already true of two keys the schema does not carry ("source", top-level "hostname"), but it
// was only argued, never tested. This case makes it a regression: the same facts in a line
// WITH the P13-A keys and in a line WITHOUT them must produce an identical host entry.
FLEET_CASE(probe, collector_reports_identically_with_or_without_the_new_keys) {
  // Same box, same numbers. The second string is the first plus clock_mhz/clock_max_mhz/
  // mem_clock_mhz/mem_clock_max_mhz/fan_rpm/power_max_w in the gpu row, rd_mibs/wr_mibs in the
  // disk row, link_mbps in the net row — appended last inside each object, exactly as probe.cpp
  // emits. Both rows carry power_w 5.1, because that existing key now carries a reading too.
  const char* kBase =
      R"JSON({"up_s":231032,"load_pct":9.8,"clock_mhz":2801,"temp_c":50.0,"power_w":null,)JSON"
      R"JSON("mem":{"used_gib":1.0,"total_gib":30.3,"swap_used_gib":0.0},)JSON"
      R"JSON("disk":[{"mnt":"/","used_gib":45.9,"total_gib":454.9,"pct":10}],)JSON"
      R"JSON("net":[{"if":"eno1","rx_mibs":0.00,"tx_mibs":0.00}],)JSON"
      R"JSON("gpu":[{"name":"amdgpu","util_pct":0,"mem_used_mib":5,"mem_total_mib":4096,)JSON"
      R"JSON("temp_c":40,"power_w":5.1,"fan_pct":null,"source":"amd-sysfs"}],)JSON"
      R"JSON("cpu_model":"Intel(R) Core(TM) i7-8809G CPU @ 3.10GHz","cpu_cores":8,)JSON"
      R"JSON("hostname":"nuc"})JSON";
  const char* kWith2c =
      R"JSON({"up_s":231032,"load_pct":9.8,"clock_mhz":2801,"temp_c":50.0,"power_w":null,)JSON"
      R"JSON("mem":{"used_gib":1.0,"total_gib":30.3,"swap_used_gib":0.0},)JSON"
      R"JSON("disk":[{"mnt":"/","used_gib":45.9,"total_gib":454.9,"pct":10,)JSON"
      R"JSON("rd_mibs":0.37,"wr_mibs":1.25}],)JSON"
      R"JSON("net":[{"if":"eno1","rx_mibs":0.00,"tx_mibs":0.00,"link_mbps":1000}],)JSON"
      R"JSON("gpu":[{"name":"amdgpu","util_pct":0,"mem_used_mib":5,"mem_total_mib":4096,)JSON"
      R"JSON("temp_c":40,"power_w":5.1,"fan_pct":null,"source":"amd-sysfs",)JSON"
      R"JSON("clock_mhz":225,"clock_max_mhz":1190,"mem_clock_mhz":300,)JSON"
      R"JSON("mem_clock_max_mhz":800,"fan_rpm":1200,"power_max_w":75.0}],)JSON"
      R"JSON("cpu_model":"Intel(R) Core(TM) i7-8809G CPU @ 3.10GHz","cpu_cores":8,)JSON"
      R"JSON("hostname":"nuc"})JSON";

  // The line with the new keys is strictly-valid JSON for the parser the collector uses.
  must_parse(kWith2c);

  col::HostEntry base;
  std::string why;
  FLEET_CHECK(col::merge_probe_json(base, kBase, why));

  col::HostEntry with;
  FLEET_CHECK(col::merge_probe_json(with, kWith2c, why));

  // Every value the collector reports is identical with or without the extra keys.
  FLEET_CHECK(with.up_s == base.up_s);
  FLEET_CHECK(with.cpu.model == base.cpu.model);
  FLEET_CHECK(with.cpu.cores == base.cpu.cores);
  FLEET_CHECK(with.cpu.load_pct == base.cpu.load_pct);
  FLEET_CHECK(with.cpu.clock_mhz == base.cpu.clock_mhz);
  FLEET_CHECK(with.mem.used_gib == base.mem.used_gib);
  FLEET_CHECK_EQ(with.disk.size(), base.disk.size());
  FLEET_CHECK(with.disk.at(0).pct == base.disk.at(0).pct);
  FLEET_CHECK_EQ(with.net.size(), base.net.size());
  FLEET_CHECK(with.net.at(0).rx_mibs == base.net.at(0).rx_mibs);
  FLEET_CHECK_EQ(with.gpus.size(), 1u);
  FLEET_CHECK(with.gpus.at(0).util_pct == base.gpus.at(0).util_pct);
  FLEET_CHECK(with.gpus.at(0).mem_total_mib == base.gpus.at(0).mem_total_mib);
  // Nothing leaked in from the new keys, and nothing the schema carries went missing.
  // power_w now carries a READING (the ruling), and it is still the row's own 5.1 — not the
  // 225 that clock_mhz claims two keys later. fan_pct is still null even though the row now
  // reports fan_rpm 1200, and nothing anywhere picked up power_max_w 75.0: the collector reads
  // named paths, it does not reinterpret its neighbours.
  FLEET_CHECK(with.gpus.at(0).power_w == base.gpus.at(0).power_w);
  FLEET_CHECK(with.gpus.at(0).power_w.has_value());
  FLEET_CHECK(with.gpus.at(0).power_w.value_or(0.0) < 10.0);
  FLEET_CHECK(!with.gpus.at(0).fan_pct.has_value());
  // The collector's own link slot (collector.hpp:139-145, a STRING) is not wired to the
  // probe's numeric link_mbps. P13-B decides that mapping; this pins that P13-A did not do it.
  FLEET_CHECK(!with.net.at(0).link.has_value());
}

// ---- the Windows collectors, driven directly (win_*) -------------------------------------
// These are the six _WIN32 branches of probe.cpp (up_s, load_pct, cpu_model, cpu_cores,
// clock_mhz, probe_mem) plus the nvidia row, which is the GPU path an X1 host actually
// answers. No box VALUE is pinned: what is pinned is that the collector answers (it is not
// null on this platform), that the numbers are in the unit and range the schema claims, and
// that a value that could not be observed is null rather than 0 or -1. A literal here would
// be a fixture that agrees with whatever this box happened to be doing at this second.
#ifdef _WIN32

FLEET_CASE(probe, win_mem_is_the_commit_and_working_set_in_gib) {
  const MemVals m = probe_mem();
  // GlobalMemoryStatusEx does not fail on a running process, so all three fields answer;
  // a null here would be the honest spelling for a read that failed, and this box's
  // fleet-probe run shows numbers, so a null is a break.
  FLEET_CHECK(m.total_gib.has_value());
  FLEET_CHECK(m.used_gib.has_value());
  FLEET_CHECK(m.swap_used_gib.has_value());
  if (m.total_gib) {
    // the unit law: GiB, not bytes and not kB (probe.cpp:550 divides by 2^30)
    FLEET_CHECK(*m.total_gib > 0.5 && *m.total_gib < 65536.0);
  }
  if (m.used_gib && m.total_gib) {
    // used = total - available, so it is inside the machine, and never negative
    FLEET_CHECK(*m.used_gib >= 0.0);
    FLEET_CHECK(*m.used_gib <= *m.total_gib);
  }
  if (m.swap_used_gib) {
    // the guard at probe.cpp:553 is what keeps this from being negative; the label is
    // approximate on Windows (commit charge, see the comment there) but never invented.
    FLEET_CHECK(*m.swap_used_gib >= 0.0);
  }
}

FLEET_CASE(probe, win_up_s_is_the_boot_clock_and_never_goes_backwards) {
  const auto first = probe_up_s();
  FLEET_CHECK(first.has_value());
  if (first) FLEET_CHECK(*first > 0);
  // GetTickCount64 is ms since boot: a second read cannot be smaller, and a clock that
  // went backwards would make the board's "up" line lie about a host that rebooted.
  const auto second = probe_up_s();
  FLEET_CHECK(second.has_value());
  if (first && second) FLEET_CHECK(*second >= *first);
}

FLEET_CASE(probe, win_load_pct_is_a_share_of_two_system_time_snapshots) {
  const auto pct = probe_load_pct();
  // GetSystemTimes answers on every Windows build, so a null here is a break, not honesty.
  FLEET_CHECK(pct.has_value());
  if (pct) {
    FLEET_CHECK(*pct >= 0.0);
    FLEET_CHECK(*pct <= 100.0);  // (total-idle)/total, so a percentage — never a count
  }
}

FLEET_CASE(probe, win_cpu_identity_and_core_count_come_from_the_registry) {
  const auto model = probe_cpu_model();
  const auto cores = probe_cpu_cores();
  const auto mhz = probe_clock_mhz();
  // RegGetValue on HKLM\HARDWARE\DESCRIPTION\... is not optional on a running NT host, and
  // cpu_cores is asserted >= 1 by run()'s own law ("wire number is >= 1 by construction").
  FLEET_CHECK(model.has_value());
  FLEET_CHECK(cores.has_value());
  FLEET_CHECK(mhz.has_value());
  if (model) {
    FLEET_CHECK(!model->empty());
    for (const char c : *model) FLEET_CHECK(c >= ' ');  // no NUL, no control byte: j_esc aside
  }
  if (cores) FLEET_CHECK(*cores >= 1);
  if (mhz) FLEET_CHECK(*mhz > 0);  // "~MHz", never MaxMHz and never 0
}

FLEET_CASE(probe, win_hostname_is_a_name_or_the_sentinel_never_empty) {
  const std::string h = probe_hostname();
  FLEET_CHECK(!h.empty());  // "unknown" is the sentinel; an empty string is neither
  for (const char c : h) FLEET_CHECK(c >= ' ' && c < '\x7f');
  FLEET_CHECK(h.size() < 255);  // the buffer's own bound, so the trim cannot be truncated
  // the value the collector will read: this box answers its own name, so the sentinel
  // would be a lie here — and the name is what the board keys a host by.
  FLEET_CHECK(h != std::string("unknown"));
}

FLEET_CASE(probe, win_gpu_rows_are_the_nvidia_query_key_set_in_order) {
  std::vector<std::string> rows;
  const bool any = gpu_nvidia(rows);  // the popen path; on a box without nvidia-smi: no rows
  const char* const kOrder[] = {"name", "util_pct", "mem_used_mib", "mem_total_mib",
                                "temp_c", "power_w", "fan_pct", "source"};
  for (const std::string& text : rows) {
    const Json row = must_parse(text);  // the same strict parser the collector uses
    FLEET_CHECK(row.is_object());
    const auto& members = row.members();
    FLEET_CHECK_EQ(members.size(), sizeof kOrder / sizeof kOrder[0]);
    for (std::size_t i = 0; i < members.size(); ++i) {
      FLEET_CHECK_EQ(members[i].key, std::string(kOrder[i]));
    }
    FLEET_CHECK_EQ(row.find("source")->as_string(), std::string("nvidia-smi"));
    // the 7-column arity guard is what makes every field below mean the queried column,
    // so the ranges are the column contract, not a box reading
    if (const Json* u = row.find("util_pct"); u && !u->is_null()) {
      FLEET_CHECK(u->as_double() >= 0.0 && u->as_double() <= 100.0);
    }
    if (const Json* f = row.find("fan_pct"); f && !f->is_null()) {
      FLEET_CHECK(f->as_double() >= 0.0 && f->as_double() <= 100.0);
    }
    if (const Json* used = row.find("mem_used_mib"); used && !used->is_null()) {
      if (const Json* total = row.find("mem_total_mib"); total && !total->is_null()) {
        FLEET_CHECK(used->as_double() <= total->as_double());  // used cannot exceed the card
      }
    }
    // "N/A" in the CSV is unobserved, and unobserved is null — never 0, which would read
    // as a card sitting at zero.
    FLEET_CHECK(row.find("power_w") != nullptr);
  }
  if (!any) FLEET_CHECK(rows.empty());
}

FLEET_CASE(probe, win_hwmon_walk_of_a_directory_with_no_hwmon_is_all_null) {
  // The Windows twin of amd_hwmon_extra_without_sensors_is_all_null: the same law (a
  // directory that exists and carries no hwmon child yields five unobserved fields, never
  // zeros), the equivalent fixture — C:\Windows really exists here and has no entry whose
  // name starts with "hwmon".
  AmdExtraVals a;
  amd_hwmon_extra("C:\\Windows", a);
  FLEET_CHECK(!a.sclk_raw);
  FLEET_CHECK(!a.mclk_raw);
  FLEET_CHECK(!a.power_raw);
  FLEET_CHECK(!a.power_cap_raw);
  FLEET_CHECK(!a.fan_rpm);

  AmdExtraVals b;
  amd_hwmon_extra("C:\\definitely_not_a_fleet_dir", b);  // does not exist: same answer
  FLEET_CHECK(!b.sclk_raw);
  FLEET_CHECK(!b.mclk_raw);
  FLEET_CHECK(!b.power_raw);
  FLEET_CHECK(!b.power_cap_raw);
  FLEET_CHECK(!b.fan_rpm);

  // and the converters keep "unobserved" unobserved — a null never becomes 0 here either
  FLEET_CHECK(!gpu_clk_mhz(a.sclk_raw));
  FLEET_CHECK(!gpu_power_w(b.power_raw));
}

#endif  // _WIN32

}  // namespace
