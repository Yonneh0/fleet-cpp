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

// fleet-test: JSON report on stdout, exit 0 iff total > 0 and fail == 0.
// Zero cases is NOT a pass — a suite that tests nothing has gated nothing.
int main(int argc, char** argv) {
  const std::string filter = argc > 1 ? argv[1] : "";
  auto cases = fleet::registry();
  std::sort(cases.begin(), cases.end(), [](const fleet::TestCase& a, const fleet::TestCase& b) {
    return a.suite == b.suite ? a.name < b.name : a.suite < b.suite;
  });

  int pass = 0, fail = 0, total = 0;
  std::printf("{\n  \"harness\": \"fleet-test\",\n  \"cases\": [");
  bool first = true;
  for (const auto& tc : cases) {
    const std::string full = tc.suite + "." + tc.name;
    if (!filter.empty() && full.find(filter) == std::string::npos)
      continue;
    ++total;
    const auto t0 = std::chrono::steady_clock::now();
    std::string err;
    bool ok = true;
    try {
      tc.run();
    } catch (const fleet::AssertionFail& e) {
      ok = false;
      err = e.msg;
    } catch (const std::exception& e) {
      ok = false;
      err = std::string("unexpected exception: ") + e.what();
    } catch (...) {
      ok = false;
      err = "unknown exception";
    }
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ok ? ++pass : ++fail;
    const std::string err_field = err.empty() ? std::string() : ", \"error\": \"" + esc(err) + "\"";
    std::printf("%s\n    {\"suite\": \"%s\", \"name\": \"%s\", \"status\": \"%s\", \"ms\": %.3f%s}",
                first ? "" : ",", tc.suite.c_str(), tc.name.c_str(), ok ? "pass" : "fail", ms,
                err_field.c_str());
    first = false;
  }
  std::printf("\n  ],\n  \"totals\": {\"cases\": %d, \"pass\": %d, \"fail\": %d},\n", total, pass,
              fail);
  const bool green = total > 0 && fail == 0;
  std::printf("  \"ok\": %s\n}\n", green ? "true" : "false");
  if (green)
    return 0;
  std::fprintf(stderr, "fleet-test: %d case(s), %d fail — zero cases is not a pass\n", total, fail);
  return 1;
}
