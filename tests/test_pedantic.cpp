// Built with -Wall -Wextra -Wpedantic -Werror on GCC/Clang (tests/CMakeLists.txt),
// so a warning the header raises in user code fails the build.
// Regressions: GCC -Wcomment on a commented-out macro ending in '\', GCC -Wpedantic on
// __int128, and clang -Wmissing-braces on StringRef{ptr, len}.
#include <slick/logger.hpp>
#include <gtest/gtest.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace {

constexpr const char* kLogFile = "test_pedantic.log";

std::string read_log() {
    std::ifstream in(kLogFile);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

class PedanticTest : public ::testing::Test {
protected:
    void SetUp() override { std::filesystem::remove(kLogFile); }
    void TearDown() override {
        slick::logger::Logger::instance().shutdown();
        slick::logger::Logger::instance().reset();
        std::filesystem::remove(kLogFile);
    }
};

} // namespace

// (a * b) >> 32 must keep the full 128-bit product on every backend.
TEST(PedanticMath, MulShift32KeepsHighBits) {
    using slick::logger::detail::mul_shift_32;
    EXPECT_EQ(mul_shift_32(1ull << 40, 1ull << 40), 1ull << 48);
    EXPECT_EQ(mul_shift_32(UINT64_MAX, UINT64_MAX), 0xFFFFFFFE00000000ull);
    EXPECT_EQ(mul_shift_32(3, 1ull << 31), 1ull);
}

TEST_F(PedanticTest, LogsDirectAndFormatArgs) {
    slick::logger::Logger::instance().init(kLogFile, 1024);
    int i = 7;
    double d = 2.5;
    std::string_view sv = "sv";
    LOG_INFO("direct {} {} {}", i, d, sv);
    LOG_INFO("args {} {} {}", std::make_format_args(i, d, sv));
#ifdef __SIZEOF_INT128__
    slick::logger::detail::int128_t s = -42;
    slick::logger::detail::uint128_t u = 42;
    LOG_INFO("int128 {} {}", std::make_format_args(s, u));
#endif
    slick::logger::Logger::instance().shutdown();

    const std::string log = read_log();
    EXPECT_NE(log.find("direct 7 2.5 sv"), std::string::npos) << log;
    EXPECT_NE(log.find("args 7 2.5 sv"), std::string::npos) << log;
    // libc++ and newer libstdc++ pass __int128 to the visitor as a handle, which the
    // logger renders through the library; older libstdc++ passes the value itself.
#ifdef __SIZEOF_INT128__
    EXPECT_NE(log.find("int128 -42 42"), std::string::npos) << log;
#endif
}
