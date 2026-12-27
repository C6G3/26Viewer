// A new version of 26Viewer takes the place of an unpacked one.

#include "TestUtil.hpp"

#include "viewer/core/SelfUpdate.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <sstream>

using namespace viewer;
namespace fs = std::filesystem;

namespace {

void writeText(const fs::path& path, std::string_view text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

ByteBuffer bytesOf(std::string_view text)
{
    const ByteSpan bytes = asBytes(text);
    return {bytes.begin(), bytes.end()};
}

/// A program in a folder, with what a user keeps beside it.
struct Program {
    fs::path root = fs::temp_directory_path() / std::format("26viewer-update-{}", std::rand()), folder = root / "26Viewer", zip = root / "new.zip";

    Program()
    {
        writeText(folder / "26Viewer.exe", "old program");
        writeText(folder / "lib/code.dll", "old code");
        writeText(folder / "gone/unused.dll", "only in the old one");
        writeText(folder / "files.txt", "26Viewer.exe\r\nlib/code.dll\r\ngone/unused.dll\r\n");
        writeText(folder / "my notes.txt", "mine");
        writeText(folder / "lib/mine.dll", "mine, too");
        writeText(folder / "new.dll", "mine, with the name of a new one");
    }
    ~Program()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    void writeZip(const ByteBuffer& data) const { std::ofstream(zip, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size())); }

    /// What is in the folder, without the work folder.
    [[nodiscard]] std::map<std::string, std::string> files() const
    {
        std::map<std::string, std::string> out;
        for (const auto& entry : fs::recursive_directory_iterator(folder)) {
            const std::string path = entry.path().lexically_relative(folder).generic_string();
            if (path.starts_with(selfupdate::kWorkFolder))
                continue;
            std::ostringstream text;
            if (!entry.is_directory())
                text << std::ifstream(entry.path(), std::ios::binary).rdbuf();
            out.emplace(path, entry.is_directory() ? "folder" : text.str());
        }
        return out;
    }
};

ByteBuffer newVersion()
{
    return test::zipFile({{"26Viewer/26Viewer.exe", bytesOf("new program")},
                          {"26Viewer/lib/code.dll", bytesOf("new code")},
                          {"26Viewer/new.dll", bytesOf("a new one")},
                          {"26Viewer/files.txt", bytesOf("26Viewer.exe\nlib/code.dll\nnew.dll\n../outside.txt\n")},
                          {"readme.txt", bytesOf("not part of it")}});
}

} // namespace

TEST_CASE("A new version takes the place of the old one, and the user's files stay")
{
    const Program program;
    program.writeZip(newVersion());
    double last = 0;
    bool isRising = true;
    const auto done = selfupdate::replaceProgram(program.folder, program.zip, [&](double share) {
        isRising = isRising && share >= last;
        last = share;
    });
    if (!done)
        FAIL(done.error().message);
    CHECK(isRising);
    CHECK(last == 1);
    const std::map<std::string, std::string> wanted{{"26Viewer.exe", "new program"},   {"files.txt", "26Viewer.exe\nlib/code.dll\nnew.dll\n../outside.txt\n"},
                                                    {"lib", "folder"},                 {"lib/code.dll", "new code"},
                                                    {"lib/mine.dll", "mine, too"},     {"my notes.txt", "mine"},
                                                    {"new.dll", "a new one"}};
    CHECK(program.files() == wanted);
    CHECK(fs::exists(program.folder / selfupdate::kWorkFolder / "old" / "26Viewer.exe")); // it may still be running
    CHECK(selfupdate::cleanUp(program.folder));
    CHECK_FALSE(fs::exists(program.folder / selfupdate::kWorkFolder));
    CHECK(program.files() == wanted);
}

TEST_CASE("When an update doesn't work out, the old version is there as before")
{
    const Program program;
    const auto before = program.files();
    CHECK_FALSE(selfupdate::replaceProgram(program.folder, program.zip)); // there is no file
    CHECK(program.files() == before);

    ByteBuffer cut = newVersion();
    cut.resize(cut.size() / 2);
    program.writeZip(cut);
    CHECK_FALSE(selfupdate::replaceProgram(program.folder, program.zip));
    CHECK(program.files() == before);

    program.writeZip(test::zipFile({{"26Viewer/26Viewer.exe", bytesOf("new program")}, {"26Viewer/files.txt", bytesOf("26Viewer.exe\nlib/code.dll\n")}}));
    const auto incomplete = selfupdate::replaceProgram(program.folder, program.zip);
    REQUIRE_FALSE(incomplete);
    CHECK(incomplete.error().message.contains("lib/code.dll is missing"));
    CHECK(program.files() == before);

    program.writeZip(test::zipFile({{"something/else.txt", bytesOf("hello")}}));
    CHECK_FALSE(selfupdate::replaceProgram(program.folder, program.zip));
    CHECK(program.files() == before);

#ifdef _WIN32
    { // another program has one of the last files open
        program.writeZip(newVersion());
        const std::ifstream open(program.folder / "gone/unused.dll");
        CHECK_FALSE(selfupdate::replaceProgram(program.folder, program.zip));
    }
    CHECK(program.files() == before);
#endif
    CHECK(selfupdate::replaceProgram(program.folder, program.zip));

    fs::remove(program.folder / "files.txt");
    CHECK_FALSE(selfupdate::replaceProgram(program.folder, program.zip)); // it wouldn't know what is whose
}
