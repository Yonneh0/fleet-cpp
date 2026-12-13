#pragma once
#include <exception>
#include <filesystem>
#include <functional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fleet {

// Every fixture that needs scratch space asks for it. Hard-coding "/tmp" is a POSIX
// assumption, and it is what made 25 native cases fail on their own setup rather than
// on the behaviour under test: /tmp simply does not exist on Windows, so mkstemp and
// mkdtemp returned failure and the cases died before checking anything. A test that
// cannot create its fixture is not a failing product — and reporting it as one buries
// the real signal, which is exactly how a suite lies.
inline std::string tmp_dir() {
  std::error_code ec;
  const auto p = std::filesystem::temp_directory_path(ec);
  if (ec)
    return "."; // a box with no temp dir still gets a writable "." or a clear failure
  return p.string();
}

} // namespace fleet

namespace fleet {

struct AssertionFail : std::exception {
  std::string msg;
  explicit AssertionFail(std::string m) : msg(std::move(m)) {}
  const char* what() const noexcept override { return msg.c_str(); }
};

struct TestCase {
  std::string suite;
  std::string name;
  std::function<void()> run;
};

std::vector<TestCase>& registry();

struct Registrar {
  Registrar(std::string suite, std::string name, std::function<void()> run);
};

} // namespace fleet

// FLEET_CASE(suite, name) — identifiers only (letters/digits/underscore); the braces that
// follow are the test body. Registration uses a generated function, not a lambda, so the
// user body stays syntactically clean.
#define FLEET_CAT3(a, b, c) a##_##b##_##c
#define FLEET_CASE(suite_name, case_name)                                                          \
  static void FLEET_CAT3(fleet_body, suite_name, case_name)();                                     \
  static const fleet::Registrar FLEET_CAT3(fleet_reg, suite_name, case_name)(                      \
      #suite_name, #case_name, &FLEET_CAT3(fleet_body, suite_name, case_name));                    \
  static void FLEET_CAT3(fleet_body, suite_name, case_name)()

#define FLEET_CHECK(cond)                                                                          \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      throw fleet::AssertionFail(std::string(__FILE__) + ":" + std::to_string(__LINE__) +          \
                                 ": " #cond);                                                      \
    }                                                                                              \
  } while (0)

#define FLEET_CHECK_EQ(a, b)                                                                       \
  do {                                                                                             \
    const auto& _a = (a);                                                                          \
    const auto& _b = (b);                                                                          \
    if (!(_a == _b)) {                                                                             \
      std::ostringstream _os;                                                                      \
      _os << __FILE__ << ":" << __LINE__ << ": " #a " == " #b << " (" << _a << " vs " << _b        \
          << ")";                                                                                  \
      throw fleet::AssertionFail(_os.str());                                                       \
    }                                                                                              \
  } while (0)

namespace fleet {

// The skip signal. A case whose premise cannot bind on this host throws this
// instead of asserting: the runner classifies each case by exception type (the
// catch ladder in src/core/test.cpp), the registry stores void() bodies so no
// return channel carries a verdict, and a skip must unwind the case body the
// way an assertion already does. The runner records "status": "skip" on the
// case line beside the named reason, counts skips apart from pass and fail,
// and a run carrying any skip is not ok: a skip is not a pass.
struct CaseSkip : std::exception {
  std::string reason;
  explicit CaseSkip(std::string r) : reason(std::move(r)) {}
  const char* what() const noexcept override { return reason.c_str(); }
};

} // namespace fleet
