#include "TestUtil.hpp"

#include "viewer/core/Hash.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>

using namespace viewer;
namespace fs = std::filesystem;
using test::TempDir;

TEST_CASE("SHA-1 test vectors")
{
    CHECK(hash::toHex(hash::sha1(asBytes(""))) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    CHECK(hash::toHex(hash::sha1(asBytes("abc"))) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    CHECK(hash::toHex(hash::sha1(asBytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")))
          == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
}

TEST_CASE("Read-only files can be replaced and stay read-only")
{
    TempDir dir("readonly");
    const fs::path file = dir.path / "sub" / "locked.txt";
    REQUIRE(writeFile(file, asBytes("original")));
    fs::permissions(file, fs::perms::owner_write, fs::perm_options::remove);

    ContentRegistry content;
    Vfs vfs;
    vfs.mountDirectory(dir.path, content);
    const VfsNode& node = *vfs.root().children().at(0)->children().at(0);
    REQUIRE(ensureBackup(file, dir.path)); // works on read-only files too
    REQUIRE(vfs.replace(node, asBytes("changed")));

    const auto now = readFile(file).value();
    CHECK(std::string(reinterpret_cast<const char*>(now.data()), now.size()) == "changed");
    CHECK((fs::status(file).permissions() & fs::perms::owner_write) == fs::perms::none);
    REQUIRE(restoreBackup(file, dir.path));

    // Allow cleanup.
    fs::permissions(file, fs::perms::owner_write, fs::perm_options::add);
    fs::permissions(backupPathFor(file, dir.path), fs::perms::owner_write, fs::perm_options::add);
}

TEST_CASE("Loose files: mount, replace with backup, restore")
{
    TempDir dir("vfs");
    REQUIRE(writeFile(dir.path / "sub" / "a.txt", asBytes("original")));

    ContentRegistry content;
    registerBuiltinContent(content);
    Vfs vfs;
    const auto report = vfs.mountDirectory(dir.path, content);
    CHECK(report.files == 1);
    CHECK(vfs.backupRoot() == dir.path);

    const VfsNode& sub = *vfs.root().children().at(0);
    const VfsNode& file = *sub.children().at(0);
    CHECK(file.virtualPath() == "sub/a.txt");
    REQUIRE(Vfs::canReplace(file));
    CHECK_FALSE(Vfs::canReplace(sub));

    // Replacing never backs up by itself; that's the user's explicit choice.
    REQUIRE(vfs.replace(file, asBytes("unbacked")));
    CHECK(findBackup(dir.path / "sub" / "a.txt", dir.path).empty());
    REQUIRE(writeFile(dir.path / "sub" / "a.txt", asBytes("original")));

    // Backups go in "<root>/backup", keeping the file's place under the root.
    const fs::path backupFile = dir.path / "backup" / "sub" / "a.txt";
    CHECK(backupPathFor(dir.path / "sub" / "a.txt", dir.path) == backupFile);
    CHECK(backupPathFor(dir.path / "sub" / "a.txt") == dir.path / "sub" / "backup" / "a.txt"); // no root: beside it
    REQUIRE(ensureBackup(dir.path / "sub" / "a.txt", vfs.backupRoot()));
    CHECK(fs::exists(backupFile));
    auto replaced = vfs.replace(file, asBytes("new contents"));
    REQUIRE(replaced);
    CHECK(replaced->backup == backupFile);
    CHECK(readFile(dir.path / "sub" / "a.txt").value() == ByteBuffer(asBytes("new contents").begin(), asBytes("new contents").end()));

    // Backing up again keeps the first backup (the true original).
    REQUIRE(vfs.replace(file, asBytes("third")));
    REQUIRE(ensureBackup(dir.path / "sub" / "a.txt", vfs.backupRoot()));
    const auto backup = readFile(backupFile).value();
    CHECK(std::string(reinterpret_cast<const char*>(backup.data()), backup.size()) == "original");

    // The backup folder isn't part of what's browsed.
    Vfs again;
    CHECK(again.mountDirectory(dir.path, content).files == 1);

    // Restore must work while another part of the app still has the file open.
    auto openHandle = RandomAccessFile::open(dir.path / "sub" / "a.txt");
    REQUIRE(openHandle);
    REQUIRE(restoreBackup(dir.path / "sub" / "a.txt", vfs.backupRoot()));
    openHandle->reset();
    const auto restored = readFile(dir.path / "sub" / "a.txt").value();
    CHECK(std::string(reinterpret_cast<const char*>(restored.data()), restored.size()) == "original");

    // Backups made by earlier versions ("a.txt.bak" beside the file) still count.
    fs::remove_all(dir.path / "backup");
    REQUIRE(writeFile(dir.path / "sub" / "a.txt.bak", asBytes("older")));
    CHECK(findBackup(dir.path / "sub" / "a.txt", dir.path) == dir.path / "sub" / "a.txt.bak");
    REQUIRE(restoreBackup(dir.path / "sub" / "a.txt", dir.path));
    const auto older = readFile(dir.path / "sub" / "a.txt").value();
    CHECK(std::string(reinterpret_cast<const char*>(older.data()), older.size()) == "older");
}

TEST_CASE("Loose files: folders with nothing in them show, skipped ones don't")
{
    TempDir dir("vfs_empty_folders");
    fs::create_directories(dir.path / "mods" / "new pack");
    fs::create_directories(dir.path / "cache" / "old");
    fs::create_directories(dir.path / "backup" / "old");
    Vfs vfs;
    vfs.mountDirectory(dir.path, ContentRegistry{}, {.ignoredDirectories = {"cache"}, .loadOrder = {}, .onArchive = {}});
    REQUIRE(vfs.root().children().size() == 2); // and TempDir's "sub"
    const VfsNode* mods = vfs.root().child("mods");
    REQUIRE(mods);
    const VfsNode* pack = mods->child("new pack");
    REQUIRE(pack);
    CHECK(pack->kind() == VfsNode::Kind::Folder);
    CHECK(pack->fileCount() == 0);
}

TEST_CASE("Loose files: what decompilers and hash tools get to know about them")
{
    TempDir dir("context");
    for (const char* name : {"car.bin", "car.txt", "Other.dat"})
        REQUIRE(writeFile(dir.path / "sub" / name, asBytes("x")));

    ContentRegistry content;
    Vfs vfs;
    REQUIRE(vfs.mountDirectory(dir.path, content).files == 3);
    const VfsNode& sub = *vfs.root().children().at(0);
    const auto find = [&](std::string_view name) -> const VfsNode& {
        for (const auto& child : sub.children())
            if (child->name() == name)
                return *child;
        FAIL("not mounted: " << name);
        return sub;
    };

    CHECK(vfs.decompileContext(find("car.bin")).fileName == "car.bin");
    auto paths = vfs.hashToolContext().loosePaths();
    std::ranges::sort(paths);
    CHECK(paths == std::vector<std::string>{"sub", "sub/Other.dat", "sub/car.bin", "sub/car.txt"});
    CHECK(vfs.hashToolContext().archivePaths().empty());

    // "car.txt" is taken by another file of the folder.
    CHECK(textPath(find("car.bin"), "out/car.bin") == fs::path("out/car.bin.txt"));
    CHECK(textPath(find("Other.dat"), "out/Other.dat") == fs::path("out/Other.txt"));
}
