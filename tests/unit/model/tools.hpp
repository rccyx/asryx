#ifndef ASRYX_TESTS_MODEL_TOOLS_HPP
#define ASRYX_TESTS_MODEL_TOOLS_HPP

#include <cstdint>
#include <string>

namespace model_test {

// sparse, so it has the real size without using the disk
void place_model(const std::string& name);
void place_quantizer(const std::string& script);
// like the real one, it leaves a file that's already there alone
void place_downloader(std::uintmax_t bytes);

} // namespace model_test

#endif // ASRYX_TESTS_MODEL_TOOLS_HPP
