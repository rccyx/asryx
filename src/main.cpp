#include "app/app.hpp"

#include <string>
#include <vector>

int main(int argc, char* argv[])
{
  const std::vector<std::string> args(argv + 1, argv + argc);
  return static_cast<int>(app::run(args));
}
