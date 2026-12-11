#ifndef ASRYX_ENGINE_TRANSCRIPTION_WHISPER_API_HPP
#define ASRYX_ENGINE_TRANSCRIPTION_WHISPER_API_HPP

#include "engine/engine.hpp"
#include "engine/transcription/vad/speech.hpp"
#include "error.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace engine::transcription::whisper {

struct _context_state;
struct _vad_state;
struct TranscribeInput;

struct Word
{
  std::int64_t t0_cs;
  std::int64_t t1_cs;
  std::string text;
  std::vector<std::int32_t> tokens;
  bool timed;
  float confidence = 1.0F;
};

class Context final
{
public:
  Context(Context&& other) noexcept;
  Context(const Context& other) = delete;
  ~Context();

  Context& operator=(Context&& other) noexcept;
  Context& operator=(const Context& other) = delete;

private:
  explicit Context(std::unique_ptr<_context_state> state);

  friend yx::Result<Context> load_context(const std::string& model_path);
  friend yx::Result<int> prompt_token_count(const Context& ctx, const std::string& prompt);
  friend yx::Result<std::vector<std::int32_t>> tokenize_prompt(const Context&, const std::string&);
  friend bool transcribe(const TranscribeInput& input);
  friend std::string read_output(const Context& ctx);
  friend std::vector<Word> read_words(const Context& ctx);

  std::unique_ptr<_context_state> _state;
};

struct Timings
{
  float encode_ms = 0.0F;
  float decode_ms = 0.0F;
  float prompt_ms = 0.0F;
  float batchd_ms = 0.0F;
  float sample_ms = 0.0F;
};

struct TranscribeInput
{
  Context* ctx;
  TranscriptionRequest* request;
  std::span<const float> samples;
  bool use_vad;
  bool permissive_no_speech;
  std::string prompt_override;
  bool fast_decode = false;
  bool token_timestamps = false;
  std::span<const std::int32_t> prompt_tokens{};
  Timings* timings = nullptr;
  bool no_prompt = false;
  bool beam_search = false;
  bool deterministic = false;
};

struct SpeechInput
{
  std::string vad_model_path;
  std::span<const float> samples;
};

yx::Result<Context> load_context(const std::string& model_path);
yx::Result<int> prompt_token_count(const Context& ctx, const std::string& prompt);
yx::Result<std::vector<std::int32_t>> tokenize_prompt(const Context& ctx,
                                                      const std::string& prompt);
bool transcribe(const TranscribeInput& input);
std::string read_output(const Context& ctx);
std::vector<Word> read_words(const Context& ctx);
double detected_speech_seconds(const SpeechInput& input);
enum class SpeechMode
{
  rolling,
  standard,
  sensitive,
};

struct SpeechActivity
{
  std::size_t end;
  double seconds;
  std::vector<vad::Interval> intervals{};
};

class VadContext final
{
public:
  VadContext(VadContext&& other) noexcept;
  VadContext(const VadContext&) = delete;
  ~VadContext();

  VadContext& operator=(VadContext&& other) noexcept;
  VadContext& operator=(const VadContext&) = delete;

private:
  explicit VadContext(std::unique_ptr<_vad_state> state);
  friend yx::Result<VadContext> load_vad_context(const std::string& model_path);
  friend yx::Result<SpeechActivity>
  speech_activity(const VadContext& ctx, std::span<const float> samples, SpeechMode mode);

  std::unique_ptr<_vad_state> _state;
};

yx::Result<VadContext> load_vad_context(const std::string& model_path);
yx::Result<SpeechActivity> speech_activity(const VadContext& ctx, std::span<const float> samples,
                                           SpeechMode mode = SpeechMode::rolling);

} // namespace engine::transcription::whisper

#endif
