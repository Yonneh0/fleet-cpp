#ifndef FLEET_RUNNER_ENGINE_HPP
#define FLEET_RUNNER_ENGINE_HPP
// p4gold2 ck-3a - llama-aware engine declaration. Included ONLY by
// src/runner/route.cpp and src/runner/main.cpp; NEVER from src/tests/ (the
// fleet-test link carries zero llama - lead ruling). Prompts are built by the
// pinned common chat-template machinery exclusively (GGUF template = ground
// truth; the hand-assembled chat form is dead code).
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "runner/window.hpp"

#include "chat.h"
#include "common.h"
#include "llama.h"

namespace fleet {
namespace runner {

struct GenStats {
  std::size_t tokens = 0;
  bool wall = false;
  bool watchdog = false;
  bool stop = false;
};

class Engine {
public:
  Engine() = default;
  ~Engine(); // route.cpp: llama_free(ctx), then llama_model_free(model)
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  bool load(const std::string& path, int ngl, std::uint32_t nctx, std::string& err);
  bool vocabAddsBos() const;
  // rc: 0 ok | 1 wall or decode error | 2 prompt/context invalid | 3 watchdog.
  // text = generated content only (templated prompt never leaks into text).
  int generate(const std::string& body, int max_tokens, const Deadline& dl, std::uint32_t seed,
               std::string& text, GenStats& st);
  // Fully-templated prompt for --print-prompt-hex (suite smoke hook).
  std::string templatedPrompt(const std::string& body, std::string& err);
  bool supportsThinking() const { return supports_thinking_; }
  const std::vector<std::string>& markers() const { return markers_; }

private:
  llama_model* model_ = nullptr;
  llama_context* ctx_ = nullptr;
  const llama_vocab* vocab_ = nullptr;
  common_chat_templates_ptr tmpls_;
  std::vector<std::string> markers_;
  bool supports_thinking_ = false;
};

} // namespace runner
} // namespace fleet

#endif // FLEET_RUNNER_ENGINE_HPP
