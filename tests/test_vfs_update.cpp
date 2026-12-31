// The tree follows the disk: Vfs::look() and Vfs::update().

#include "TestUtil.hpp"

#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Vfs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <map>
#include <ranges>

using namespace viewer;
namespace fs = std::filesystem;
using test::TempDir;

namespace {

/// An archive made for these tests: "BOX", then a line "path=contents" for each file.
class Box final : public Archive {
public:
    explicit Box(fs::path path, std::string_view text) : m_path(std::move(path))
    {
        for (const auto part : text | std::views::split('\n') | std::views::drop(1)) {
            const std::string line(part.begin(), part.end());
            const auto equals = line.find('=');
            if (equals == std::string::npos)
                continue;
            m_contents.push_back(line.substr(equals + 1));
            m_entries.push_back({line.substr(0, equals), m_contents.back().size(), m_contents.back().size(), std::nullopt,
                                 std::hash<std::string>{}(m_contents.back())});
        }
    }
    std::string_view formatName() const noexcept override { return "Box"; }
    const fs::path& path() const noexcept override { return m_path; }
    std::span<const ArchiveEntry> entries() const noexcept override { return m_entries; }
    Result<ByteBuffer> read(std::size_t index) const override
    {
        const ByteSpan bytes = asBytes(m_contents.at(index));
        return ByteBuffer(bytes.begin(), bytes.end());
    }

private:
    fs::path m_path;
    std::vector<ArchiveEntry> m_entries;
    std::vector<std::string> m_contents;
};

class BoxFormat final : public ArchiveFormat {
public:
    std::string_view name() const noexcept override { return "Box"; }
    std::vector<std::string> extensions() const override { return {"box"}; }
    bool probe(ByteSpan, const fs::path&) const override { return true; }
    Result<std::unique_ptr<Archive>> open(const fs::path& path) const override
    {
        ++opened;
        auto data = readFile(path);
        if (!data)
            return std::unexpected(data.error());
        const std::string text(reinterpret_cast<const char*>(data->data()), data->size());
        if (!text.starts_with("BOX"))
            return fail(ErrorCode::InvalidFormat, "'{}' isn't a box", path.filename().string());
        return std::make_unique<Box>(path, text);
    }
    mutable int opened = 0;
};

/// Follows a tree by what the listener is told only, as a view does.
class Mirror final : public VfsListener {
public:
    explicit Mirror(const Vfs& vfs) : m_vfs(vfs), m_top(copyOf(vfs.root())) {}

    void aboutToInsert(const VfsNode& parent, std::size_t first, std::size_t count) override { begin(parent, first, count); }
    void inserted() override
    {
        std::vector<Copy>& rows = rowsOf(*m_parent);
        REQUIRE(m_first <= rows.size());
        REQUIRE(m_parent->children().size() == rows.size() + m_count);
        for (std::size_t i = 0; i < m_count; ++i)
            rows.insert(rows.begin() + static_cast<std::ptrdiff_t>(m_first + i), copyOf(*m_parent->children()[m_first + i]));
        m_parent = nullptr;
    }
    void aboutToRemove(const VfsNode& parent, std::size_t first, std::size_t count) override { begin(parent, first, count); }
    void removed() override
    {
        std::vector<Copy>& rows = rowsOf(*m_parent);
        REQUIRE(m_first + m_count <= rows.size());
        const auto from = rows.begin() + static_cast<std::ptrdiff_t>(m_first);
        rows.erase(from, from + static_cast<std::ptrdiff_t>(m_count));
        REQUIRE(m_parent->children().size() == rows.size());
        m_parent = nullptr;
    }
    void changed(const VfsNode& node) override { told.push_back(node.virtualPath()); }

    /// The tree and its copy hold the same, and the tree's rows and sums are right.
    void check() const { check(m_vfs.root(), m_top); }

    std::vector<std::string> told; ///< Nodes with another size, date or number of files.

private:
    struct Copy {
        std::string name;
        std::vector<Copy> children;
    };
    static Copy copyOf(const VfsNode& node)
    {
        Copy copy{node.name(), {}};
        for (const auto& child : node.children())
            copy.children.push_back(copyOf(*child));
        return copy;
    }
    std::vector<Copy>& rowsOf(const VfsNode& node)
    {
        return node.parent() ? rowsOf(*node.parent()).at(node.row()).children : m_top.children;
    }
    void begin(const VfsNode& parent, std::size_t first, std::size_t count)
    {
        REQUIRE(m_parent == nullptr);
        REQUIRE(count > 0);
        m_parent = &parent;
        m_first = first;
        m_count = count;
    }
    static void check(const VfsNode& node, const Copy& copy)
    {
        INFO(node.virtualPath());
        REQUIRE(node.children().size() == copy.children.size());
        std::uint64_t size = 0;
        std::size_t files = 0;
        for (std::size_t row = 0; row < copy.children.size(); ++row) {
            const VfsNode& child = *node.children()[row];
            CHECK(toLower(child.name()) == toLower(copy.children[row].name));
            CHECK(child.row() == row);
            CHECK(child.parent() == &node);
            CHECK(node.child(child.name()) == &child);
            check(child, copy.children[row]);
            size += child.size();
            files += child.fileCount();
        }
        if (node.isContainer()) {
            CHECK(node.size() == size);
            CHECK(node.fileCount() == files);
        }
    }

    const Vfs& m_vfs;
    Copy m_top;
    const VfsNode* m_parent = nullptr;
    std::size_t m_first = 0, m_count = 0;
};

const VfsNode* find(const Vfs& vfs, std::string_view where)
{
    const VfsNode* node = &vfs.root();
    for (const auto part : where | std::views::split('/'))
        node = node ? node->child(std::string_view(part.begin(), part.end())) : nullptr;
    return node;
}

/// All files in the tree with their contents.
std::map<std::string, std::string> contents(const Vfs& vfs)
{
    std::map<std::string, std::string> out;
    for (const VfsNode* file : Vfs::collectFiles(vfs.root())) {
        const auto data = vfs.read(*file);
        out[file->virtualPath()] = data ? std::string(reinterpret_cast<const char*>(data->data()), data->size()) : "?";
    }
    return out;
}

/// Writes a file with a date nothing else has: two writes in a row may get the same one.
void put(const fs::path& path, std::string_view text)
{
    static int count = 0;
    REQUIRE(writeFile(path, asBytes(text)));
    fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(1) + std::chrono::seconds(++count));
}

struct Fixture {
    TempDir dir;
    std::shared_ptr<BoxFormat> format = std::make_shared<BoxFormat>();
    ContentRegistry content;
    Vfs vfs;

    explicit Fixture(const std::string& name) : dir("update_" + name) { content.addArchiveFormat(format); }

    /// Looks at `where` and updates the tree; what it says is checked on the way.
    VfsUpdate update(std::string_view where = {}, bool deep = true, bool force = false)
    {
        const VfsNode* node = where.empty() ? &vfs.root() : find(vfs, where);
        REQUIRE(node);
        Mirror mirror(vfs);
        VfsUpdate done = vfs.update(vfs.look(*node, content, deep, force), mirror);
        mirror.check();
        told = mirror.told;
        CHECK(vfs.look(*node, content, deep).empty()); // nothing is left to do
        return done;
    }
    /// The tree is what a new one would be.
    void checkLikeNew() const
    {
        Vfs again;
        again.mountDirectory(dir.path, content);
        CHECK(contents(vfs) == contents(again));
        CHECK(vfs.root().size() == again.root().size());
    }

    std::vector<std::string> told;
};

} // namespace

TEST_CASE("The tree follows the disk: files and folders")
{
    Fixture f("files");
    const fs::path& dir = f.dir.path;
    put(dir / "a.txt", "a");
    put(dir / "sub" / "b.txt", "b");
    put(dir / "sub" / "c.txt", "c");
    put(dir / "sub" / "deep" / "d.txt", "d");
    f.vfs.mountDirectory(dir, f.content);
    CHECK(f.vfs.look(f.vfs.root(), f.content).empty());

    const VfsNode* a = find(f.vfs, "a.txt");
    const VfsNode* b = find(f.vfs, "sub/b.txt");
    const VfsNode* c = find(f.vfs, "sub/c.txt");
    const VfsNode* deep = find(f.vfs, "sub/deep");

    SECTION("changed, new and deleted files")
    {
        put(dir / "sub" / "b.txt", "longer than before");
        fs::remove(dir / "sub" / "c.txt");
        put(dir / "sub" / "0 first.txt", "0");
        put(dir / "sub" / "z last.txt", "z");
        const VfsUpdate done = f.update();
        CHECK(done.changed == std::vector<const VfsNode*>{b});
        CHECK(done.added == 2);
        CHECK(done.removed == 1);
        CHECK(std::ranges::contains(f.told, std::string("sub"))); // its size is another one
        // What is still there is the same object, what is gone isn't in the tree but can be asked for its name.
        CHECK(find(f.vfs, "a.txt") == a);
        CHECK(find(f.vfs, "sub/b.txt") == b);
        CHECK(f.vfs.contains(*b));
        CHECK_FALSE(f.vfs.contains(*c));
        CHECK(c->name() == "c.txt");
        CHECK(f.vfs.findByName("z last.txt") == find(f.vfs, "sub/z last.txt"));
        CHECK(f.vfs.findByName("c.txt") == nullptr);
    }
    SECTION("a new folder is read with everything in it, a deleted one goes")
    {
        put(dir / "mods" / "car" / "car.txt", "vroom");
        fs::create_directories(dir / "mods" / "empty");
        fs::remove_all(dir / "sub" / "deep");
        const VfsUpdate done = f.update();
        CHECK(done.added == 1);
        CHECK(done.removed == 1);
        REQUIRE(find(f.vfs, "mods/empty"));
        CHECK_FALSE(f.vfs.contains(*deep));
    }
    SECTION("only the folder that was asked about")
    {
        put(dir / "a.txt", "changed");
        put(dir / "sub" / "b.txt", "changed");
        put(dir / "sub" / "deep" / "d.txt", "changed");
        CHECK(f.update("sub", /*deep=*/false).changed == std::vector<const VfsNode*>{b});
        CHECK(f.update("sub").changed == std::vector<const VfsNode*>{find(f.vfs, "sub/deep/d.txt")});
        CHECK(f.update("a.txt").changed == std::vector<const VfsNode*>{a}); // a file: the folder it is in
    }
    SECTION("a folder that is gone when it is looked at")
    {
        fs::remove_all(dir / "sub");
        CHECK(f.update("sub/deep", /*deep=*/false).removed == 3);
        CHECK(find(f.vfs, "sub") == nullptr);
    }
    SECTION("a file where a folder was, and the other way round")
    {
        fs::remove_all(dir / "sub");
        fs::remove(dir / "a.txt");
        put(dir / "sub", "a file now");
        put(dir / "a.txt" / "inside.txt", "a folder now");
        const VfsUpdate done = f.update();
        CHECK(done.added == 2);
        CHECK(done.removed == 4);
    }
    SECTION("another spelling of a name")
    {
        fs::rename(dir / "a.txt", dir / "a tmp");
        fs::rename(dir / "a tmp", dir / "A.TXT");
        put(dir / "A.TXT", "a");
        CHECK(f.update().changed == std::vector<const VfsNode*>{a});
        CHECK(a->name() == "A.TXT");
    }
    SECTION("the backups are not part of it")
    {
        put(dir / "backup" / "a.txt", "a");
        CHECK(f.vfs.look(f.vfs.root(), f.content).empty());
    }
    SECTION("the whole folder is gone")
    {
        const TempDir elsewhere("update_elsewhere");
        fs::rename(dir, elsewhere.path / "moved");
        const VfsChanges changes = f.vfs.look(f.vfs.root(), f.content);
        CHECK(changes.empty());
        CHECK(changes.warnings().size() == 1);
        fs::rename(elsewhere.path / "moved", dir);
    }
    f.checkLikeNew();
}

TEST_CASE("The tree follows the disk: archives")
{
    Fixture f("archives");
    const fs::path& dir = f.dir.path;
    put(dir / "a.box", "BOX\nmodels/car.model=old\nmodels/tree.model=tree\nreadme.txt=read me");
    put(dir / "sub" / "b.box", "BOX\nother.txt=other");
    put(dir / "sub" / "c.txt", "c");
    f.vfs.mountDirectory(dir, f.content);
    REQUIRE(f.format->opened == 2);
    const VfsNode* a = find(f.vfs, "a.box");
    const VfsNode* car = find(f.vfs, "a.box/models/car.model");
    const VfsNode* tree = find(f.vfs, "a.box/models/tree.model");
    const VfsNode* readme = find(f.vfs, "a.box/readme.txt");
    const Archive* before = a->archive();

    SECTION("only the one that changed is read again")
    {
        put(dir / "a.box", "BOX\nmodels/car.model=new\nmodels/tree.model=tree\nmodels/boat.model=boat");
        const VfsUpdate done = f.update();
        CHECK(f.format->opened == 3);
        CHECK(done.changed == std::vector<const VfsNode*>{car}); // the same size: its stamp shows it
        CHECK(done.added == 1);
        CHECK(done.removed == 1);
        CHECK(find(f.vfs, "a.box") == a);
        CHECK(find(f.vfs, "a.box/models/tree.model") == tree);
        CHECK(a->archive() != before);
        CHECK(tree->archive() == a->archive());
        // The old archive is handed out, for whoever still has a pointer to it.
        REQUIRE(done.oldArchives.size() == 1);
        CHECK(done.oldArchives.front().get() == before);
        CHECK(readme->archive() == before);
    }
    SECTION("reading it again anyway")
    {
        CHECK(f.vfs.look(*a, f.content).empty());
        CHECK(f.update("a.box/models", true, /*force=*/true).nothing()); // something in it stands for the archive
        CHECK(a->archive() != before);
        CHECK(f.format->opened == 3);
    }
    SECTION("deleted, and a new one")
    {
        fs::remove(dir / "a.box");
        put(dir / "sub" / "new.box", "BOX\nx/y.txt=y");
        const VfsUpdate done = f.update();
        CHECK(done.removed == 3);
        CHECK(done.added == 1);
        CHECK(done.oldArchives.size() == 1);
        CHECK(f.format->opened == 3);
    }
    SECTION("one that doesn't open is a plain file until it does")
    {
        put(dir / "sub" / "b.box", "nothing of the sort");
        CHECK(f.update("sub").added == 1);
        const VfsNode* b = find(f.vfs, "sub/b.box");
        CHECK(b->isFile());
        CHECK(f.vfs.unreadableArchives() == std::vector<std::string>{"'b.box' isn't a box (in sub)"});
        put(dir / "sub" / "b.box", "still not a box");
        CHECK(f.update("sub").changed == std::vector<const VfsNode*>{b});
        CHECK(f.vfs.unreadableArchives().size() == 1);
        put(dir / "sub" / "b.box", "BOX\nother.txt=back");
        f.update("sub");
        CHECK(find(f.vfs, "sub/b.box/other.txt"));
        CHECK(f.vfs.unreadableArchives().empty());
    }
    SECTION("replaced while it is open")
    {
        // Archives stay open all the time: that must not keep others from changing them.
        const auto open = RandomAccessFile::open(dir / "a.box");
        REQUIRE(open);
        std::error_code ec;
        fs::rename(dir / "a.box", dir / "a.old", ec);
        CHECK_FALSE(ec);
        put(dir / "a.box", "BOX\nmodels/car.model=new");
        const VfsUpdate done = f.update();
        CHECK(done.changed == std::vector<const VfsNode*>{car});
        CHECK(done.removed == 2);
        CHECK(done.added == 1); // a.old
    }
    f.checkLikeNew();
}

TEST_CASE("The tree follows the disk: an archive that was opened on its own")
{
    Fixture f("single");
    const fs::path file = f.dir.path / "a.box";
    put(file, "BOX\none.txt=1\ntwo.txt=2");
    const auto top = f.vfs.mountArchive(file, f.content);
    REQUIRE(top);
    CHECK((*top)->modified());
    CHECK(f.vfs.look(f.vfs.root(), f.content).empty());

    put(file, "BOX\none.txt=1\nthree.txt=3");
    const VfsUpdate done = f.update();
    CHECK(done.added == 1);
    CHECK(done.removed == 1);
    CHECK(f.vfs.root().children().front().get() == *top); // still the same node

    // The tree keeps what it has when the file can't be read, whatever the reason.
    put(file, "broken");
    CHECK(f.vfs.look(**top, f.content).empty());
    CHECK(f.vfs.look(**top, f.content).warnings().size() == 1);
    fs::remove(file);
    CHECK(f.vfs.look(**top, f.content).empty());
    CHECK(f.vfs.look(**top, f.content).warnings().size() == 1);
    CHECK((*top)->children().size() == 2);
}

TEST_CASE("The tree follows the disk: one change after the other, looked at before either was made")
{
    Fixture f("order");
    const fs::path& dir = f.dir.path;
    put(dir / "sub" / "a.txt", "a");
    put(dir / "sub" / "b.txt", "b");
    f.vfs.mountDirectory(dir, f.content);
    const VfsNode& sub = *find(f.vfs, "sub");

    put(dir / "sub" / "c.txt", "c");
    VfsChanges first = f.vfs.look(sub, f.content); // a and b as before, c is new
    fs::remove(dir / "sub" / "a.txt");
    VfsChanges second = f.vfs.look(f.vfs.root(), f.content); // a is gone, c is new
    fs::remove_all(dir / "sub");
    VfsChanges third = f.vfs.look(f.vfs.root(), f.content);

    Mirror mirror(f.vfs);
    f.vfs.update(std::move(second), mirror);
    f.vfs.update(std::move(first), mirror); // says that a is as before, but it isn't there any more
    mirror.check();
    CHECK(find(f.vfs, "sub/a.txt") == nullptr);
    CHECK(find(f.vfs, "sub/c.txt"));
    VfsChanges fourth = f.vfs.look(sub, f.content);
    f.vfs.update(std::move(third), mirror);
    f.vfs.update(std::move(fourth), mirror); // about a folder that was taken out
    mirror.check();
    CHECK(f.vfs.root().children().empty());
}

TEST_CASE("From a place on the disk to the tree")
{
    Fixture f("closest");
    const fs::path& dir = f.dir.path;
    put(dir / "sub" / "a.txt", "a");
    put(dir / "sub" / "one.box", "BOX\nx.txt=x");
    f.vfs.mountDirectory(dir, f.content);
    CHECK(f.vfs.closestOnDisk(dir) == &f.vfs.root());
    CHECK(f.vfs.closestOnDisk(dir / "SUB") == find(f.vfs, "sub"));
    CHECK(f.vfs.closestOnDisk(dir / "sub" / "a.txt") == find(f.vfs, "sub/a.txt"));
    CHECK(f.vfs.closestOnDisk(dir / "sub" / "one.box") == find(f.vfs, "sub/one.box"));
    CHECK(f.vfs.closestOnDisk(dir / "sub" / "new" / "deeper") == find(f.vfs, "sub"));
    CHECK(f.vfs.closestOnDisk(dir.parent_path()) == nullptr);
    CHECK(f.vfs.closestOnDisk(dir.parent_path() / "somewhere else") == nullptr);

    Vfs alone;
    REQUIRE(alone.mountArchive(dir / "sub" / "one.box", f.content));
    CHECK(alone.closestOnDisk(dir / "sub" / "one.box") == alone.root().children().front().get());
    CHECK(alone.closestOnDisk(dir / "sub") == alone.root().children().front().get());
    CHECK(alone.closestOnDisk(dir) == nullptr);
}

TEST_CASE("One file on its own is shown, and followed when it changes")
{
    Fixture f("one_file");
    const fs::path file = f.dir.path / "letter.txt";
    put(file, "hello");
    put(f.dir.path / "other.txt", "not opened");
    const auto node = f.vfs.mountFile(file, f.content);
    REQUIRE(node);
    CHECK(contents(f.vfs) == std::map<std::string, std::string>{{"letter.txt", "hello"}});
    CHECK(f.vfs.backupRoot() == f.dir.path);
    CHECK(f.vfs.closestOnDisk(file) == *node);

    put(file, "hello again");
    const VfsUpdate done = f.update("letter.txt");
    CHECK(done.changed == std::vector{*node});
    CHECK(contents(f.vfs) == std::map<std::string, std::string>{{"letter.txt", "hello again"}});
    REQUIRE(f.vfs.replace(**node, asBytes("mine")));
    CHECK(readFile(file)->size() == 4);

    fs::remove(file); // the tree keeps it, and says what is wrong
    const VfsChanges gone = f.vfs.look(f.vfs.root(), f.content);
    CHECK(gone.empty());
    CHECK(gone.warnings().size() == 1);
    CHECK_FALSE(Vfs().mountFile(file, f.content));
}

#ifdef _WIN32
TEST_CASE("Archives that are still being written wait")
{
    Fixture f("unfinished");
    const fs::path& dir = f.dir.path;
    put(dir / "old.box", "BOX\na.txt=before");
    f.vfs.mountDirectory(dir, f.content);
    const auto unfinished = [&] {
        Mirror mirror(f.vfs);
        VfsChanges changes = f.vfs.look(f.vfs.root(), f.content);
        std::vector<std::string> names;
        for (const fs::path& path : changes.unfinished())
            names.push_back(path.filename().string());
        CHECK(changes.warnings().empty());
        f.vfs.update(std::move(changes), mirror);
        mirror.check();
        return names;
    };
    {
        std::ofstream old(dir / "old.box", std::ios::binary), fresh(dir / "fresh.box", std::ios::binary);
        std::ofstream text(dir / "log.txt", std::ios::binary);
        old << "B" << std::flush;
        fresh << "B" << std::flush;
        text << "one" << std::flush;
        CHECK(isBeingWritten(dir / "old.box"));
        CHECK(unfinished() == std::vector<std::string>{"fresh.box", "old.box"});
        // The tree keeps the old archive and doesn't show half a new one; a plain file needs no waiting.
        CHECK(find(f.vfs, "old.box")->kind() == VfsNode::Kind::Archive);
        CHECK(find(f.vfs, "old.box/a.txt"));
        CHECK_FALSE(find(f.vfs, "fresh.box"));
        CHECK(find(f.vfs, "log.txt")->size() == 3);
        CHECK(f.vfs.unreadableArchives().empty());
        old << "OX\na.txt=after";
        fresh << "OX\nb.txt=new";
    }
    CHECK_FALSE(isBeingWritten(dir / "old.box"));
    CHECK(unfinished().empty());
    CHECK(contents(f.vfs) == std::map<std::string, std::string>{
                                 {"fresh.box/b.txt", "new"}, {"log.txt", "one"}, {"old.box/a.txt", "after"}});
    CHECK(f.vfs.archiveCount() == 2);
}
#endif
