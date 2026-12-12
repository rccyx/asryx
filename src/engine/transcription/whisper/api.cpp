#include "engine/transcription/whisper/api.hpp"

#include "constants/constants.hpp"
#include "engine/transcription/inference/backend.hpp"
#include "platform/result.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>
#include <unistd.h>
#include <utility>

#ifdef __GNUC__
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wshadow"
#endif

#include <whisper.h>

#ifdef __GNUC__
#  pragma GCC diagnostic pop
#endif

namespace engine::transcription::whisper {

namespace {

struct _context_deleter
{
  void operator()(whisper_context* ctx) const
  {
    if (ctx != nullptr) {
      whisper_free(ctx);
    }
  }
};

using _raw_context = std::unique_ptr<whisper_context, _context_deleter>;

const char* _language(whisper_context* ctx, const std::string& language)
{
  if (whisper_is_multilingual(ctx) == 0) {
    return constants::config::english_language.data();
  }

  if (language.empty() || language == constants::config::auto_language) {
    return nullptr;
  }

  return language.c_str();
}

// whisper's callback requires a mutable void pointer.
// cppcheck-suppress constParameterCallback
bool _abort_requested(void* user_data)
{
  if (user_data == nullptr) {
    return false;
  }

  const auto* marker_path = static_cast<const std::string*>(user_data);
  std::error_code error;
  return !marker_path->empty() && std::filesystem::exists(*marker_path, error);
}

void _silence_logs(ggml_log_level level, const char* text, void* user_data)
{
  (void)user_data;
  if (level == GGML_LOG_LEVEL_ERROR || level == GGML_LOG_LEVEL_WARN) {
    (void)std::fputs(text, stderr);
  }
}

whisper_context_params _context_params()
{
  whisper_context_params params = whisper_context_default_params();

  if (inference::uses_gpu()) {
    params.use_gpu = true;
    params.gpu_device = 0;
  }
  else {
    params.use_gpu = false;
  }

  return params;
}

whisper_full_params _transcription_params(const TranscribeInput& input, whisper_context* ctx)
{
  whisper_full_params params = whisper_full_default_params(
      input.beam_search ? WHISPER_SAMPLING_BEAM_SEARCH : WHISPER_SAMPLING_GREEDY);

  params.temperature = 0.0F;
  params.temperature_inc = (input.fast_decode || input.deterministic) ? 0.0F : 0.2F;
  if (input.beam_search) {
    params.beam_search.beam_size = 5;
  }
  params.greedy.best_of = input.fast_decode ? 1 : 5;
  params.no_context = true;

  params.n_threads = inference::resolve_threads();
  params.print_progress = false;
  params.print_realtime = false;
  params.print_timestamps = false;
  params.no_timestamps = false;
  params.token_timestamps = input.token_timestamps;

  params.suppress_blank = true;
  params.suppress_nst = true;

  if (input.permissive_no_speech) {
    params.no_speech_thold = 1.01F;
  }

  params.language = _language(ctx, input.request->language);
  params.detect_language = false;

  const std::string& active_prompt =
      input.prompt_override.empty() ? input.request->prompt : input.prompt_override;
  if (input.no_prompt) {
    params.initial_prompt = nullptr;
    params.prompt_tokens = nullptr;
    params.prompt_n_tokens = 0;
  }
  else if (input.prompt_tokens.empty()) {
    params.initial_prompt = active_prompt.empty() ? nullptr : active_prompt.c_str();
  }
  else {
    params.prompt_tokens = input.prompt_tokens.data();
    params.prompt_n_tokens = static_cast<int>(input.prompt_tokens.size());
  }

  params.vad = input.use_vad;
  params.vad_model_path = input.request->vad_model_path.c_str();
  params.vad_params = whisper_vad_default_params();

  params.abort_callback = _abort_requested;
  params.abort_callback_user_data = &input.request->cancel_marker_path;

  return params;
}

} // namespace

struct _context_state
{
  _raw_context ctx;
};

Context::Context(Context&& other) noexcept = default;

Context::~Context() = default;

Context& Context::operator=(Context&& other) noexcept = default;

Context::Context(std::unique_ptr<_context_state> state)
    : _state(std::move(state))
{
}

ryx::Result<Context, std::error_code> load_context(const std::string& model_path)
{
  whisper_log_set(_silence_logs, nullptr);
  // whisper gives no reason when it can't load a file, so check access first for a
  // real errno. a readable file it still refuses isn't a model it understands
  return platform::sys(access(model_path.c_str(), R_OK))
      .and_then([&model_path](int) -> ryx::Result<Context, std::error_code> {
        auto state = std::make_unique<_context_state>();
        state->ctx.reset(whisper_init_from_file_with_params(model_path.c_str(), _context_params()));
        if (state->ctx == nullptr) {
          return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
        }
        return ryx::ok(Context(std::move(state)));
      });
}

int prompt_token_count(const Context& ctx, const std::string& prompt)
{
  whisper_context* const raw_ctx = ctx._state->ctx.get();
  const int count = whisper_tokenize(raw_ctx, prompt.c_str(), nullptr, 0);
  return count < 0 ? -count : count;
}

ryx::Result<std::vector<std::int32_t>, std::error_code> tokenize_prompt(const Context& ctx,
                                                                        const std::string& prompt)
{
  const int count = prompt_token_count(ctx, prompt);
  std::vector<std::int32_t> tokens(static_cast<std::size_t>(count));
  if (count != 0 &&
      whisper_tokenize(ctx._state->ctx.get(), prompt.c_str(), tokens.data(), count) != count)
  {
    return ryx::err(std::make_error_code(std::errc::value_too_large));
  }
  return ryx::ok(std::move(tokens));
}

ryx::Result<void, int> transcribe(const TranscribeInput& input)
{
  whisper_context* const ctx = input.ctx->_state->ctx.get();
  auto params = _transcription_params(input, ctx);
  if (input.timings != nullptr) {
    whisper_reset_timings(ctx);
  }
  const int status =
      whisper_full(ctx, params, input.samples.data(), static_cast<int>(input.samples.size()));
  if (input.timings != nullptr) {
    const std::unique_ptr<whisper_timings> timings(whisper_get_timings(ctx));
    if (timings) {
      *input.timings = {.encode_ms = timings->encode_ms,
                        .decode_ms = timings->decode_ms,
                        .prompt_ms = timings->prompt_ms,
                        .batchd_ms = timings->batchd_ms,
                        .sample_ms = timings->sample_ms};
    }
  }
  if (status == 0) {
    return ryx::ok();
  }
  return ryx::err(status);
}

std::string read_output(const Context& ctx)
{
  std::string output;
  const int segments = whisper_full_n_segments(ctx._state->ctx.get());

  for (int i = 0; i < segments; ++i) {
    const char* const text = whisper_full_get_segment_text(ctx._state->ctx.get(), i);

    if (text != nullptr) {
      output += text;
    }
  }

  return output;
}

std::vector<Word> read_words(const Context& ctx)
{
  auto* const raw = ctx._state->ctx.get();
  const whisper_token eot = whisper_token_eot(raw);
  const int n_segments = whisper_full_n_segments(raw);
  std::vector<Word> words;

  for (int s = 0; s < n_segments; ++s) {
    const std::int64_t seg_t0 = std::max<std::int64_t>(0, whisper_full_get_segment_t0(raw, s));
    const std::int64_t seg_t1 = std::max<std::int64_t>(seg_t0, whisper_full_get_segment_t1(raw, s));
    const int n_tokens = whisper_full_n_tokens(raw, s);

    std::vector<Word> seg_words;

    for (int t = 0; t < n_tokens; ++t) {
      const whisper_token_data data = whisper_full_get_token_data(raw, s, t);
      if (data.id >= eot) {
        continue;
      }

      const char* const raw_text = whisper_full_get_token_text(raw, s, t);
      if (raw_text == nullptr || raw_text[0] == '\0') {
        continue;
      }

      const bool timed =
          data.t0 >= seg_t0 && data.t1 >= data.t0 && (data.t1 > data.t0 || data.t0 > seg_t0);
      const auto t0 = timed ? std::clamp<std::int64_t>(data.t0, seg_t0, seg_t1) : seg_t0;
      const auto t1 = timed ? std::clamp<std::int64_t>(data.t1, t0, seg_t1) : seg_t1;
      std::string piece(raw_text);
      const bool starts_word =
          seg_words.empty() || static_cast<unsigned char>(piece.front()) <= 0x20U;
      if (starts_word) {
        seg_words.push_back({t0, t1, std::move(piece), {data.id}, timed, data.p});
      }
      else {
        auto& word = seg_words.back();
        word.t0_cs = std::min(word.t0_cs, t0);
        word.t1_cs = std::max(word.t1_cs, t1);
        word.text += piece;
        word.confidence += (data.p - word.confidence) / static_cast<float>(word.tokens.size() + 1);
        word.tokens.push_back(data.id);
        word.timed = word.timed && timed;
      }
    }

    // Whisper can collapse a suffix of token times onto the segment end,
    // especially on a short final window
    const auto collapsed =
        std::ranges::count_if(seg_words, [](const Word& word) { return word.t0_cs == word.t1_cs; });
    if (collapsed > 1) {
      for (auto& word : seg_words) {
        word.t0_cs = seg_t0;
        word.t1_cs = seg_t1;
        word.timed = false;
      }
    }

    std::move(seg_words.begin(), seg_words.end(), std::back_inserter(words));
  }

  return words;
}

} // namespace engine::transcription::whisper
