#include "engine/transcription/inference/backend.hpp"
#include "engine/transcription/whisper/api.hpp"
#include "platform/result.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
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

struct _vad_context_deleter
{
  void operator()(whisper_vad_context* vctx) const
  {
    if (vctx != nullptr) {
      whisper_vad_free(vctx);
    }
  }
};

using _vad_context = std::unique_ptr<whisper_vad_context, _vad_context_deleter>;

struct _vad_segments_deleter
{
  void operator()(whisper_vad_segments* segments) const
  {
    if (segments != nullptr) {
      whisper_vad_free_segments(segments);
    }
  }
};

using _vad_segments = std::unique_ptr<whisper_vad_segments, _vad_segments_deleter>;

_vad_segments _speech_segments(const SpeechInput& input)
{
  const _vad_context ctx(whisper_vad_init_from_file_with_params(
      input.vad_model_path.c_str(), whisper_vad_default_context_params()));
  if (!ctx) {
    return {};
  }

  return _vad_segments(whisper_vad_segments_from_samples(ctx.get(), whisper_vad_default_params(),
                                                         input.samples.data(),
                                                         static_cast<int>(input.samples.size())));
}

} // namespace

double detected_speech_seconds(const SpeechInput& input)
{
  const auto segments = _speech_segments(input);
  if (!segments) {
    return 0.0;
  }

  double total_cs = 0.0;
  const int n = whisper_vad_segments_n_segments(segments.get());

  for (int i = 0; i < n; ++i) {
    total_cs += static_cast<double>(whisper_vad_segments_get_segment_t1(segments.get(), i) -
                                    whisper_vad_segments_get_segment_t0(segments.get(), i));
  }

  return total_cs / 100.0;
}

struct _vad_state
{
  _vad_context ctx;
};

VadContext::VadContext(VadContext&& other) noexcept = default;
VadContext::~VadContext() = default;
VadContext& VadContext::operator=(VadContext&& other) noexcept = default;

VadContext::VadContext(std::unique_ptr<_vad_state> state)
    : _state(std::move(state))
{
}

ryx::Result<VadContext, std::error_code> load_vad_context(const std::string& model_path)
{
  // same reasoning as load_context: access gives the errno whisper won't
  return platform::sys(access(model_path.c_str(), R_OK))
      .and_then([&model_path](int) -> ryx::Result<VadContext, std::error_code> {
        auto state = std::make_unique<_vad_state>();
        auto params = whisper_vad_default_context_params();
        params.n_threads = std::min(2, inference::resolve_threads());
        state->ctx.reset(whisper_vad_init_from_file_with_params(model_path.c_str(), params));
        if (!state->ctx) {
          return ryx::err(std::make_error_code(std::errc::illegal_byte_sequence));
        }
        whisper_vad_reset_state(state->ctx.get());
        return ryx::ok(VadContext(std::move(state)));
      });
}

namespace {
void _add_frame(SpeechActivity& activity, std::size_t begin, std::size_t end)
{
  if (!activity.intervals.empty() && activity.end == begin) {
    activity.intervals.back().end = end;
  }
  else {
    activity.intervals.push_back({begin, end});
  }
  activity.end = end;
  activity.seconds += static_cast<double>(end - begin) / WHISPER_SAMPLE_RATE;
}
} // namespace

std::optional<SpeechActivity> speech_activity(const VadContext& ctx, std::span<const float> samples)
{
  // Silero v6.2 at 16 kHz emits one probability per 512-sample frame.
  constexpr std::size_t FRAME = 512;
  auto* vad = ctx._state->ctx.get();
  if (!whisper_vad_detect_speech_no_reset(vad, samples.data(), static_cast<int>(samples.size()))) {
    return std::nullopt;
  }
  const auto count = (samples.size() + FRAME - 1) / FRAME;
  if (whisper_vad_n_probs(vad) != static_cast<int>(count)) {
    return std::nullopt;
  }
  const auto* probs = whisper_vad_probs(vad);
  SpeechActivity activity{.end = 0, .seconds = 0};
  for (std::size_t i = 0; i < count; ++i) {
    if (!std::isfinite(probs[i])) {
      return std::nullopt;
    }
    if (probs[i] < 0.30F) {
      continue;
    }
    const auto begin = i * FRAME;
    const auto end = std::min(samples.size(), begin + FRAME);
    _add_frame(activity, begin, end);
  }
  return activity;
}

} // namespace engine::transcription::whisper
