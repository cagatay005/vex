#include "temp_file.hpp"
#include "test.hpp"

#include "vex/io/mapped_file.hpp"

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
