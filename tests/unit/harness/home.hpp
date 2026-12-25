#ifndef ASRYX_TESTS_HARNESS_HOME_HPP
#define ASRYX_TESTS_HARNESS_HOME_HPP

#include <filesystem>

namespace harness {

// an empty HOME that is also the working directory, gone when the test ends
class TemporaryHome final
{
private:
  std::filesystem::path _path;

public:
  TemporaryHome();
  TemporaryHome(const TemporaryHome&) = delete;
  TemporaryHome& operator=(const TemporaryHome&) = delete;
  TemporaryHome(TemporaryHome&&) = delete;
  TemporaryHome& operator=(TemporaryHome&&) = delete;
  ~TemporaryHome();
};

} // namespace harness

#endif // ASRYX_TESTS_HARNESS_HOME_HPP
