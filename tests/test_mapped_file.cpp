#include "temp_file.hpp"
#include "test.hpp"

#include "vex/io/mapped_file.hpp"
#include "vex/scan/lines.hpp"
#include "vex/util/platform.hpp"

#if !VEX_WINDOWS
#include <csignal>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <string>
#include <system_error>
#include <utility>

using vex::io::MappedFile;
using vex::test::TempFile;

TEST_CASE("mapped_file: maps file contents") {
    TempFile file("hello\nworld\n");
    auto mapped = MappedFile::open(file.path());
    CHECK_EQ(mapped.size(), std::size_t{12});
    CHECK_EQ(mapped.view(), std::string_view("hello\nworld\n"));
}

TEST_CASE("mapped_file: empty file yields empty view") {
    TempFile file("");
    auto mapped = MappedFile::open(file.path());
    CHECK(mapped.empty());
    CHECK_EQ(mapped.view().size(), std::size_t{0});
}

TEST_CASE("mapped_file: large file spanning many pages") {
    std::string content;
    for (int i = 0; i < 100000; ++i) {
        content += "line " + std::to_string(i) + "\n";
    }
    TempFile file(content);
    auto mapped = MappedFile::open(file.path(), vex::io::AccessPattern::Random);
    CHECK_EQ(mapped.size(), content.size());
    CHECK(mapped.view() == content);
}

TEST_CASE("mapped_file: missing file throws system_error") {
    bool caught = false;
    try {
        (void)MappedFile::open(vex::test::temp_dir() + "/vex_definitely_missing_file");
    } catch (const std::system_error& e) {
        caught = e.code() == std::errc::no_such_file_or_directory;
    }
    CHECK(caught);
}

TEST_CASE("mapped_file: directory is rejected") {
    CHECK_THROWS(MappedFile::open(vex::test::temp_dir()));
}

TEST_CASE("mapped_file: move transfers ownership") {
    TempFile file("abc");
    auto a = MappedFile::open(file.path());
    const char* ptr = a.data();

    MappedFile b = std::move(a);
    CHECK(a.data() == nullptr);
    CHECK(a.empty());
    CHECK(b.data() == ptr);
    CHECK_EQ(b.view(), std::string_view("abc"));

    MappedFile c;
    c = std::move(b);
    CHECK(b.data() == nullptr);
    CHECK_EQ(c.view(), std::string_view("abc"));
}

#if !VEX_WINDOWS
TEST_CASE("mapped_file: a file truncated while mapped reads as zeros, not SIGBUS") {
    std::string content;
    for (int i = 0; i < 100000; ++i) {
        content += "line " + std::to_string(i) + "\n";
    }
    vex::test::TempFile tmp(content);
    auto file = vex::io::MappedFile::open(tmp.path());
    CHECK(!file.damaged());
    CHECK_EQ(::truncate(tmp.path().c_str(), 100), 0);
    // Without the guard, touching the vanished pages kills the process.
    std::size_t zeros = 0;
    for (const char c : file.view()) {
        zeros += c == '\0' ? 1 : 0;
    }
    CHECK(file.damaged());
    CHECK(zeros > 0);
    (void)vex::scan::count_lines(file.view()); // the SIMD kernels survive too

    // The guard is per mapping: a fresh, intact mapping is not damaged, and a
    // moved-from mapping hands its state over.
    vex::test::TempFile other("a\nb\n");
    auto fresh = vex::io::MappedFile::open(other.path());
    CHECK(!fresh.damaged());
    auto moved = std::move(file);
    CHECK(moved.damaged());
}

// The handler that was installed before vex ran must still see the signal: the
// default action kills the child with SIGBUS, a sanitizer reports it and exits
// with its own status (ASan 1, TSan 66). The child must never exit with 0 (signal
// swallowed) or 2 (test setup failed).
static bool not_swallowed(int status) {
    if (WIFSIGNALED(status)) {
        return WTERMSIG(status) == SIGBUS;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) != 0 && WEXITSTATUS(status) != 2;
}

TEST_CASE("mapped_file: faults outside mappings still reach the previous handler") {
    // A SIGBUS that is not caused by a vex mapping must still terminate the
    // process: checked in a child, which raises SIGBUS itself.
    auto file = vex::io::MappedFile::open(vex::test::TempFile("x").path());
    (void)file;
    const pid_t child = ::fork();
    if (child == 0) {
        ::raise(SIGBUS);
        ::_exit(0); // reached only if the signal was swallowed
    }
    int status = 0;
    CHECK_EQ(::waitpid(child, &status, 0), child);
    CHECK(not_swallowed(status));

    // A real fault in a mapping vex does not own: also fatal, as without vex.
    vex::test::TempFile foreign(std::string(1 << 16, 'x'));
    const pid_t child2 = ::fork();
    if (child2 == 0) {
        const int fd = ::open(foreign.path().c_str(), O_RDONLY);
        auto* p = static_cast<const volatile char*>(::mmap(nullptr, 1 << 16, PROT_READ, MAP_PRIVATE, fd, 0));
        if (fd < 0 || p == MAP_FAILED || ::truncate(foreign.path().c_str(), 0) != 0) {
            ::_exit(2);
        }
        volatile char sink = p[1 << 15];
        (void)sink;
        ::_exit(0); // reached only if the fault was swallowed
    }
    CHECK_EQ(::waitpid(child2, &status, 0), child2);
    CHECK(not_swallowed(status));
}
#endif
