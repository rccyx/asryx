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
        return ryx::ok(VadContext(std::move(state)));
      });
}

std::optional<SpeechActivity> speech_activity(const VadContext& ctx, std::span<const float> samples,
                                              SpeechMode mode)
{
  // Digital silence contains no speech. Avoid a neural-network pass without
  // applying an amplitude threshold that could discard quiet words.
  if (std::ranges::all_of(samples, [](float sample) { return sample == 0.0F; })) {
    return SpeechActivity{.end = 0, .seconds = 0.0};
  }
  auto params = whisper_vad_default_params();
  if (mode != SpeechMode::standard) {
    params.min_speech_duration_ms = 100;
    params.min_silence_duration_ms = 300;
  }
  if (mode == SpeechMode::sensitive) {
    params.threshold = 0.30F;
    params.min_speech_duration_ms = 70;
  }
  const _vad_segments segments(whisper_vad_segments_from_samples(
      ctx._state->ctx.get(), params, samples.data(), static_cast<int>(samples.size())));
  if (!segments) {
    return std::nullopt;
  }

  const int count = whisper_vad_segments_n_segments(segments.get());
  if (count == 0) {
    return SpeechActivity{.end = 0, .seconds = 0.0};
  }

  SpeechActivity activity{.end = 0, .seconds = 0.0};
  constexpr double SAMPLES_PER_CS = WHISPER_SAMPLE_RATE / 100.0;
  const auto sample_at = [&](float cs) {
    return static_cast<std::uint64_t>(std::clamp(static_cast<double>(cs) * SAMPLES_PER_CS, 0.0,
                                                 static_cast<double>(samples.size())));
  };
  for (int i = 0; i < count; ++i) {
    const auto t0 = whisper_vad_segments_get_segment_t0(segments.get(), i);
    const auto t1 = whisper_vad_segments_get_segment_t1(segments.get(), i);
    if (!std::isfinite(t0) || !std::isfinite(t1) || t1 < t0) {
      return std::nullopt;
    }
    const auto begin = sample_at(t0);
    const auto end = sample_at(t1);
    if (end <= begin) {
      continue;
    }
    if (!activity.intervals.empty() && begin <= activity.intervals.back().end) {
      activity.intervals.back().end = std::max(end, activity.intervals.back().end);
    }
    else {
      activity.intervals.push_back({begin, end});
    }
  }
  for (const auto& interval : activity.intervals) {
    activity.seconds += static_cast<double>(interval.end - interval.begin) / WHISPER_SAMPLE_RATE;
    activity.end = static_cast<std::size_t>(interval.end);
  }
  return activity;
}

} // namespace engine::transcription::whisper
