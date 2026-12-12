#include "core/test.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace fleet {

std::vector<TestCase>& registry() {
  static std::vector<TestCase> cases;
  return cases;
}

Registrar::Registrar(std::string suite, std::string name, std::function<void()> run) {
  registry().push_back({std::move(suite), std::move(name), std::move(run)});
}

} // namespace fleet

namespace {

std::string esc(const std::string& s) {
  std::string o;
  for (char c : s) {
    switch (c) {
    case '"':
      o += "\\\"";
      break;
    case '\\':
      o += "\\\\";
      break;
    case '\n':
      o += "\\n";
      break;
    case '\r':
      o += "\\r";
      break;
    case '\t':
      o += "\\t";
      break;
    default:
      if (static_cast<unsigned char>(c) < 0x20) {
        char buf[7];
        std::snprintf(buf, sizeof buf, "\\u%04x", c);
        o += buf;
      } else {
        o += c;
      }
    }
  }
  return o;
}

} // namespace

// fleet-test: JSON report on stdout, exit 0 iff total > 0, fail == 0, and skip == 0.
// Zero cases is NOT a pass — a suite that tests nothing has gated nothing.
int main(int argc, char** argv) {
  const std::string filter = argc > 1 ? argv[1] : "";
  auto cases = fleet::registry();
  std::sort(cases.begin(), cases.end(), [](const fleet::TestCase& a, const fleet::TestCase& b) {
    return a.suite == b.suite ? a.name < b.name : a.suite < b.suite;
  });

  int pass = 0, fail = 0, skip = 0, total = 0;
  std::printf("{\n  \"harness\": \"fleet-test\",\n  \"cases\": [");
  bool first = true;
  for (const auto& tc : cases) {
    const std::string full = tc.suite + "." + tc.name;
    if (!filter.empty() && full.find(filter) == std::string::npos)
      continue;
    ++total;
    const auto t0 = std::chrono::steady_clock::now();
    std::string err, reason;
    bool ok = true, skipped = false;
    try {
      tc.run();
    } catch (const fleet::AssertionFail& e) {
      ok = false;
      err = e.msg;
    } catch (const fleet::CaseSkip& e) {
      // A skip is not a fail: the case named why its premise cannot bind on
      // this run. Counted apart, reported as "skip", and the run carrying it
      // is not ok — a skip is not a pass.
      skipped = true;
      reason = e.reason;
    } catch (const std::exception& e) {
      ok = false;
      err = std::string("unexpected exception: ") + e.what();
    } catch (...) {
      ok = false;
      err = "unknown exception";
    }
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    skipped ? ++skip : (ok ? ++pass : ++fail);
    // Pass and fail lines keep their exact byte shape; only a skip line adds
    // a field — its named reason.
    std::string extra;
    if (skipped)
      extra = ", \"reason\": \"" + esc(reason) + "\"";
    else if (!err.empty())
      extra = ", \"error\": \"" + esc(err) + "\"";
    std::printf("%s\n    {\"suite\": \"%s\", \"name\": \"%s\", \"status\": \"%s\", \"ms\": %.3f%s}",
                first ? "" : ",", tc.suite.c_str(), tc.name.c_str(),
                skipped ? "skip" : (ok ? "pass" : "fail"), ms, extra.c_str());
    first = false;
  }
  std::printf("\n  ],\n  \"totals\": {\"cases\": %d, \"pass\": %d, \"fail\": %d, \"skip\": %d},\n",
              total, pass, fail, skip);
  // ok means: cases ran, nothing failed, nothing skipped. A run carrying a skip
  // is not a clean pass — the harness cannot tell an expected skip from an
  // unexpected one, and a green verdict hiding one rebuilds the quiet false
  // green this harness exists to stop. Skips stay fully visible instead: a
  // count in totals, a status and a named reason on the case line.
  const bool green = total > 0 && fail == 0 && skip == 0;
  std::printf("  \"ok\": %s\n}\n", green ? "true" : "false");
  if (green)
    return 0;
  if (skip > 0)
    std::fprintf(stderr, "fleet-test: %d case(s), %d fail, %d skip — a skip is not a pass\n", total,
                 fail, skip);
  else
    std::fprintf(stderr, "fleet-test: %d case(s), %d fail — zero cases is not a pass\n", total,
                 fail);
  return 1;
}
