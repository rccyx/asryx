#include "harness/home.hpp"

#include <cstdlib>
#include <libassert/assert.hpp>
#include <string>
#include <system_error>

namespace harness {

TemporaryHome::TemporaryHome()
{
  auto name = (std::filesystem::temp_directory_path() / "asryx-test-XXXXXX").string();
  ASSERT(mkdtemp(name.data()) != nullptr);
  _path = name;
  ASSERT(setenv("HOME", _path.c_str(), 1) == 0);
  std::filesystem::current_path(_path);
}

TemporaryHome::~TemporaryHome()
{
  std::error_code ignored;
  std::filesystem::current_path(_path.parent_path(), ignored);
  std::filesystem::remove_all(_path, ignored);
}

} // namespace harness
