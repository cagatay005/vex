#include "test.hpp"

#include <stdexcept>

TEST_CASE("harness: checks pass") {
    CHECK(1 + 1 == 2);
    CHECK_EQ(std::string("vex"), std::string("vex"));
    CHECK_THROWS(throw std::runtime_error("boom"));
}
