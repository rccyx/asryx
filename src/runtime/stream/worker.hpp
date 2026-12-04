#ifndef ASRYX_RUNTIME_STREAM_WORKER_HPP
#define ASRYX_RUNTIME_STREAM_WORKER_HPP
#include "error.hpp"

#include <filesystem>
#include <string>

namespace runtime::stream::worker {
struct Transcript
{
  std::string text;
  std::string warning;
};

yx::Result<Transcript> compute(const std::filesystem::path& dir);
} // namespace runtime::stream::worker
#endif
