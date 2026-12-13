// p4gold2 ck-3a - runner llama side: chat templates via common_chat machinery
// ONLY (lead ruling: GGUF template is ground truth; wrapChat hand-assembly is
// dead and was never re-authored). NEVER a fleet-test input (links llama).
// G16 law: marker-shaped stop bytes are CONSTRUCTED from hex, never spelled,
// and nothing in the stop list ever reads fuel/prompt bytes.
#include "runner/engine.hpp"
#include "runner/window.hpp"

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// Measured at the pinned commit: llama_batch_get_one/llama_decode are
// DEPRECATED (llama_process/llama_batch_ext era) but remain the proven surface
// the shipped tools drive. The runner stays on the proven API; the notice is
// suppressed HERE ONLY (our TU), never repo-wide.
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

namespace fleet {
namespace runner {

namespace {
// Hex-built marker bytes: assembled from bytes as the scrub.hpp
// transcript-hygiene law requires (G16: never spelled, never from fuel).
std::string mk(std::initializer_list<int> bs) {
  std::string s;
  for (const int b : bs)
    s.push_back(static_cast<char>(b));
  return s;
}
std::string kImStart() {
  return mk({0x3C, 0x7C, 0x69, 0x6D, 0x5F, 0x73, 0x74, 0x61, 0x72, 0x74, 0x7C, 0x3E});
}
std::string kImEnd() { return mk({0x3C, 0x7C, 0x69, 0x6D, 0x5F, 0x65, 0x6E, 0x64, 0x7C, 0x3E}); }
std::string kImSep() { return mk({0x3C, 0x7C, 0x69, 0x6D, 0x5F, 0x73, 0x65, 0x70, 0x7C, 0x3E}); }
std::string kThinkOpen() { return mk({0x3C, 0x74, 0x68, 0x69, 0x6E, 0x6B, 0x3E}); }
std::string kThinkClose() { return mk({0x3C, 0x2F, 0x74, 0x68, 0x69, 0x6E, 0x6B, 0x3E}); }

common_chat_templates_inputs makeInputs(const std::string& body) {
  common_chat_templates_inputs in;
  common_chat_msg msg;
  msg.role = "user";
  msg.content = body;
  in.messages.push_back(std::move(msg));
  in.add_generation_prompt = true;
  in.use_jinja = true;
  // Extraction route never thinks: the disabled form is what the model was
  // trained on (bank finding: empty think block before answering). The library
  // default is enabled, so it must be said here, not assumed. Templates that do
  // not branch on the flag simply ignore it.
  in.enable_thinking = false;
  return in;
}
} // namespace

bool Engine::load(const std::string& path, int ngl, std::uint32_t nctx, std::string& err) {
  llama_model_params mp = llama_model_default_params();
  mp.n_gpu_layers = ngl;
  model_ = llama_model_load_from_file(path.c_str(), mp);
  if (model_ == nullptr) {
    err = "model load failed";
    return false;
  }
  llama_context_params cp = llama_context_default_params();
  cp.n_ctx = nctx;
  ctx_ = llama_init_from_model(model_, cp);
  if (ctx_ == nullptr) {
    err = "context init failed";
    return false;
  }
  vocab_ = llama_model_get_vocab(model_);
  if (vocab_ == nullptr) {
    err = "vocab missing";
    return false;
  }
  tmpls_ = common_chat_templates_init(model_, std::string(), std::string(), std::string());
  if (!tmpls_) {
    err = "template init failed";
    return false;
  }
  supports_thinking_ = common_chat_templates_support_enable_thinking(tmpls_.get());
  // G16 vocab-marker pre-pass vocabulary: hex-built chatml/think forms plus
  // the model's own BOS piece (constructed from its token, never spelled).
  markers_ = {kImStart(), kImEnd(), kImSep(), kThinkOpen(), kThinkClose()};
  const llama_token bos = llama_vocab_bos(vocab_);
  if (bos >= 0) {
    char buf[128];
    const int32_t n = llama_token_to_piece(vocab_, bos, buf, sizeof(buf), 0, true);
    if (n > 0)
      markers_.emplace_back(buf, static_cast<std::size_t>(n));
  }
  return true;
}

Engine::~Engine() {
  if (ctx_ != nullptr)
    llama_free(ctx_); // context only; the model is owned separately
  if (model_ != nullptr)
    llama_model_free(model_);
}

bool Engine::vocabAddsBos() const { return llama_vocab_get_add_bos(vocab_); }

std::string Engine::templatedPrompt(const std::string& body, std::string& err) {
  const common_chat_templates_inputs in = makeInputs(body);
  common_chat_params p = common_chat_templates_apply(tmpls_.get(), in);
  std::string prompt = p.prompt.str();
  if (prompt.empty())
    err = "template produced empty prompt";
  return prompt;
}

int Engine::generate(const std::string& body, int max_tokens, const Deadline& dl,
                     std::uint32_t seed, std::string& text, GenStats& st) {
  common_chat_params p = common_chat_templates_apply(tmpls_.get(), makeInputs(body));
  const std::string prompt = p.prompt.str();
  if (prompt.empty())
    return 2;
  std::vector<llama_token> toks = common_tokenize(vocab_, prompt, true, true);
  const std::uint32_t nctx = llama_n_ctx(ctx_);
  if (toks.empty() || toks.size() + static_cast<std::size_t>(max_tokens) + 8 > nctx) {
    return 2;
  }

  // Fixed non-fuel stop list: hex-built markers + template-declared stops.
  const std::string im_end = kImEnd();
  const std::string im_sep = kImSep();
  std::vector<std::string> stops{im_end, im_sep};
  for (const auto& s : p.additional_stops)
    stops.push_back(s);

  llama_sampler_chain_params sp = llama_sampler_chain_default_params();
  llama_sampler* smpl = llama_sampler_chain_init(sp);
  llama_sampler_chain_add(smpl, llama_sampler_init_temp(0.0f)); // determinism: greedy
  llama_sampler_chain_add(smpl, llama_sampler_init_dist(seed)); // seed 1234 (law)

  int rc = 0;
  const std::size_t nb = llama_n_batch(ctx_);
  std::size_t pos = 0;
  // Only bytes appended after this point can END a marker that straddles a
  // piece boundary, so the straddle scan below never restarts at zero.
  const std::size_t marker_back =
      (im_end.size() > im_sep.size() ? im_end.size() : im_sep.size()) - 1;
  while (pos < toks.size()) { // prompt decode in n_batch slices
    const int n = static_cast<int>((toks.size() - pos) < nb ? (toks.size() - pos) : nb);
    llama_batch b = llama_batch_get_one(toks.data() + pos, n);
    if (llama_decode(ctx_, b) != 0) {
      rc = 1;
      break;
    }
    pos += static_cast<std::size_t>(n);
    if (dl.breached(nowMonoUs())) {
      st.wall = true;
      rc = 1;
      break;
    }
  }

  RepetitionWatchdog wd(8, 3);
  if (rc == 0) {
    for (int i = 0; i < max_tokens; ++i) {
      const llama_token t = llama_sampler_sample(smpl, ctx_, -1);
      llama_sampler_accept(smpl, t);
      ++st.tokens;
      // Stop decided BEFORE the piece lands in the output: a stop marker is
      // template chrome, not content, and marker bytes inside the text make
      // the final JSONL line unparseable (claims lost).
      bool stop_hit = llama_vocab_is_eog(vocab_, t);
      char buf[256];
      const int32_t pn =
          stop_hit ? 0 : llama_token_to_piece(vocab_, t, buf, sizeof(buf), 0, true);
      // A negative piece length means the token could not be rendered; casting
      // it to size_t below would ask for an absurd append. Honest abort.
      if (!stop_hit && pn < 0) {
        rc = 1;
        break;
      }
      if (!stop_hit && pn > 0) {
        const std::string_view piece(buf, static_cast<std::size_t>(pn));
        for (const std::string& s : stops) {
          if (s.size() == piece.size() && s == piece) {
            stop_hit = true;
            break;
          }
        }
      }
      if (!stop_hit) {
        text.append(buf, static_cast<std::size_t>(pn));
        // A marker can span pieces; cut the text at its first occurrence.
        const std::size_t before = text.size() - pn;
        const std::size_t scan_from = before > marker_back ? before - marker_back : 0;
        std::size_t cut = text.find(im_end, scan_from);
        const std::size_t cut_sep = text.find(im_sep, scan_from);
        if (cut_sep != std::string::npos && (cut == std::string::npos || cut_sep < cut))
          cut = cut_sep;
        if (cut != std::string::npos) {
          text.resize(cut);
          stop_hit = true;
        }
      }
      if (stop_hit) {
        st.stop = true;
        break;
      }
      wd.feed(static_cast<std::int32_t>(t));
      if (wd.tripped()) {
        st.watchdog = true;
        rc = 3;
        break;
      }
      llama_token one = t;
      llama_batch b1 = llama_batch_get_one(&one, 1);
      if (llama_decode(ctx_, b1) != 0) {
        rc = 1;
        break;
      }
      if (dl.breached(nowMonoUs())) {
        st.wall = true;
        rc = 1;
        break;
      }
    }
  }
  llama_sampler_free(smpl);
  return rc;
}

} // namespace runner
} // namespace fleet

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
