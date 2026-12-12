#include "constants/constants.hpp"
#include "runtime/runtime.hpp"
#include "tests/tests.hpp"

#include <iostream>
#include <libassert/assert.hpp>

void run_test_lock()
{
  ASSERT(runtime::status() == constants::runtime::idle_state);

  std::cout << "test_lock passed\n";
}
