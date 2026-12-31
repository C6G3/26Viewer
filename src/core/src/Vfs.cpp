#include "VfsBuilder.hpp"

#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <ranges>

namespace viewer {

namespace fs = std::filesystem;

namespace {

std::string u8(const fs::path& p)
{
    auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

std::optional<std::chrono::system_clock::time_point> diskTime(const fs::directory_entry& e)
{
    std::error_code ec;
    const auto t = e.last_write_time(ec);
    if (ec)
        return std::nullopt;
    return std::chrono::clock_cast<std::chrono::system_clock>(t);
}

} // namespace

bool looksTheSame(const VfsNode& node, const fs::directory_entry& entry)
{
    std::error_code ec;
    return node.packedSize() == entry.file_size(ec) && !ec && node.modified() == diskTime(entry);
}

int compareNodes(const VfsNode& a, const VfsNode& b)
{
    if (a.isContainer() != b.isContainer())
        return a.isContainer() ? -1 : 1;
    return toLower(a.name()).compare(toLower(b.name()));
}

// ---- VfsNode -----------------------------------------------------------------

std::string VfsNode::virtualPath() const
{
    return pathRelativeTo(nullptr);
}

std::string VfsNode::pathRelativeTo(const VfsNode* ancestor) const
{
    std::vector<const VfsNode*> chain;
    for (const VfsNode* n = this; n && n != ancestor && n->m_parent; n = n->m_parent)
        chain.push_back(n);
    std::string out;
    for (const VfsNode* n : chain | std::views::reverse) {
        if (!out.empty())
            out += '/';
        out += n->m_name;
    }
    return out;
}

const VfsNode* VfsNode::container() const noexcept
{
    for (const VfsNode* n = m_parent; n; n = n->m_parent)
        if (n->m_kind == Kind::Archive)
            return n;
    return nullptr;
}

VfsNode* VfsNode::child(std::string_view name) const
{
    if (!m_lookup)
        return nullptr;
    const auto it = m_lookup->find(toLower(name));
    return it == m_lookup->end() ? nullptr : it->second;
}

// ---- Vfs -----------------------------------------------------------------------

Vfs::Vfs() : m_root(std::make_unique<VfsNode>()) {}
Vfs::~Vfs() = default;

VfsNode* Vfs::addChild(VfsNode& parent, std::string_view name, VfsNode::Kind kind)
{
    auto node = std::make_unique<VfsNode>();
    node->m_kind = kind;
    node->m_name = std::string(name);
    node->m_parent = &parent;
    VfsNode* raw = node.get();
    if (!parent.m_lookup)
        parent.m_lookup = std::make_unique<std::unordered_map<std::string, VfsNode*>>();
    (*parent.m_lookup)[toLower(name)] = raw;
    parent.m_children.push_back(std::move(node));
    return raw;
}

VfsNode* Vfs::ensureFolder(VfsNode& parent, std::string_view relativePath)
{
    VfsNode* current = &parent;
    for (auto part : relativePath | std::views::split('/')) {
        const std::string_view name(part.begin(), part.end());
        if (name.empty())
            continue;
        VfsNode* known = current->child(name);
        current = known && known->isContainer() ? known : addChild(*current, name, VfsNode::Kind::Folder);
    }
    return current;
}

void Vfs::Builder::cantOpen(const VfsNode& file, Error error)
{
    const std::string inside = file.parent() ? file.parent()->virtualPath() : std::string();
    if (const std::string place = above.empty() || inside.empty() ? above + inside : above + '/' + inside; !place.empty())
        error.message += " (in " + place + ")";
    unreadable[&file] = error.message;
    report.warnings.push_back(std::move(error));
}

void Vfs::Builder::populate(VfsNode& archiveNode, const Archive& archive)
{
    archiveNode.m_archive = &archive;
    ++report.archives;
    for (const std::string& folder : archive.emptyFolders())
        ensureFolder(archiveNode, folder);
    const auto entries = archive.entries();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        const auto slash = e.path.find_last_of('/');
        VfsNode* folder = slash == std::string::npos
                              ? &archiveNode
                              : ensureFolder(archiveNode, std::string_view(e.path).substr(0, slash));
        const auto name = slash == std::string::npos ? std::string_view(e.path)
                                                     : std::string_view(e.path).substr(slash + 1);
        auto nested = archive.openNested(i);
        if (nested && *nested) {
            VfsNode* inner = addChild(*folder, name, VfsNode::Kind::Archive);
            inner->m_entryIndex = i;
            inner->m_diskPath = archiveNode.m_diskPath;
            inner->m_packedSize = e.packedSize;
            inner->m_modified = e.modified;
            archives.push_back(std::move(*nested));
            populate(*inner, *archives.back());
            continue;
        }
        VfsNode* file = addChild(*folder, name, VfsNode::Kind::File);
        file->m_archive = &archive;
        file->m_entryIndex = i;
        file->m_size = e.size;
        file->m_packedSize = e.packedSize;
        file->m_modified = e.modified;
        if (!nested)
            cantOpen(*file, std::move(nested.error()));
    }
}

VfsNode* Vfs::Builder::addFile(VfsNode& folder, const fs::directory_entry& entry)
{
    std::error_code ec;
    const std::string name = u8(entry.path().filename());
    const auto fill = [&](VfsNode& node) {
        node.m_diskPath = entry.path();
        const auto size = entry.file_size(ec);
        node.m_packedSize = ec ? 0 : size;
        node.m_modified = diskTime(entry);
    };
    std::optional<Error> problem;
    if (const ArchiveFormat* format = content.findArchiveFormat(entry.path())) {
        if (options.onArchive && !options.onArchive(entry.path())) {
            stopped = true;
            return nullptr;
        }
        if (auto archive = format->open(entry.path())) {
            VfsNode* node = addChild(folder, name, VfsNode::Kind::Archive);
            fill(*node);
            archives.push_back(std::move(*archive));
            populate(*node, *archives.back());
            return node;
        } else if (unfinished && isBeingWritten(entry.path())) {
            unfinished->push_back(entry.path());
            return nullptr;
        } else {
            problem = std::move(archive.error());
        }
    }
    VfsNode* file = addChild(folder, name, VfsNode::Kind::File);
    fill(*file);
    file->m_size = file->m_packedSize;
    if (problem)
        cantOpen(*file, std::move(*problem));
    return file;
}

void Vfs::Builder::readFolder(VfsNode& folder, const fs::path& directory, const VfsNode* before, bool deep, bool top)
{
    std::error_code ec;
    std::vector<fs::directory_entry> entries;
    for (fs::directory_iterator it(directory, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::directory_iterator(); it.increment(ec))
        entries.push_back(*it);
    // Always the same order, so that archives are too.
    std::ranges::sort(entries, {}, [](const fs::directory_entry& e) { return e.path().filename(); });

    for (const fs::directory_entry& entry : entries) {
        const std::string name = u8(entry.path().filename());
        const VfsNode* known = before ? before->child(name) : nullptr;
        if (entry.is_directory(ec)) {
            // The originals kept in "<game>/backup" aren't part of the game.
            if (const std::string lower = toLower(name);
                std::ranges::contains(options.ignoredDirectories, lower) || (top && lower == kBackupFolder))
                continue;
            if (known && known->kind() != VfsNode::Kind::Folder)
                known = nullptr;
            VfsNode* inner = ensureFolder(folder, name);
            if (known && !deep)
                same->insert(inner);
            else if (!entry.is_symlink(ec))
                readFolder(*inner, entry.path(), known, deep, false);
        } else if (entry.is_regular_file(ec)) {
            if (known && known != readAgain && looksTheSame(*known, entry))
                same->insert(addChild(folder, name, known->kind()));
            else if (!addFile(folder, entry) && known && !stopped) // unfinished: it stays as it was
                same->insert(addChild(folder, name, known->kind()));
        }
        if (stopped)
            return;
    }
}

void Vfs::addUp(VfsNode& node)
{
    std::uint64_t size = 0, packed = 0;
    std::size_t files = 0;
    for (const auto& child : node.m_children) {
        size += child->m_size;
        packed += child->m_packedSize;
        files += child->m_fileCount;
    }
    // Archive nodes keep their on-disk size as "packed" so the UI can show both.
    if (node.m_kind != VfsNode::Kind::Archive)
        node.m_packedSize = packed;
    node.m_size = size;
    node.m_fileCount = files;
}

void Vfs::finalize(VfsNode& node)
{
    if (node.isFile()) {
        node.m_fileCount = 1;
        return;
    }
    for (auto& child : node.m_children)
        finalize(*child);
    std::ranges::sort(node.m_children, [](const auto& a, const auto& b) { return compareNodes(*a, *b) < 0; });
    for (std::size_t i = 0; i < node.m_children.size(); ++i)
        node.m_children[i]->m_row = i;
    addUp(node);
}

MountReport Vfs::mountDirectory(const fs::path& directory, const ContentRegistry& content,
                                const MountOptions& options)
{
    MountReport report;
    m_content = &content;
    if (m_backupRoot.empty())
        m_backupRoot = directory;
    m_directory = directory;
    m_options = options;
    m_options.onArchive = {}; // only while mounting
    std::error_code ec;
    if (const fs::directory_iterator it(directory, ec); ec) {
        report.warnings.push_back({ErrorCode::Io, "cannot scan '" + u8(directory) + "': " + ec.message()});
        return report;
    }
    Builder builder{.content = content, .options = options, .report = report, .archives = m_archives,
                    .unreadable = m_unreadable, .above = {}};
    builder.readFolder(*m_root, directory, nullptr, /*deep=*/true, /*top=*/true);
    finalize(*m_root);
    report.files = m_root->fileCount();
    return report;
}

Result<const VfsNode*> Vfs::mountArchive(const fs::path& file, const ContentRegistry& content)
{
    const ArchiveFormat* format = content.findArchiveFormat(file);
    if (!format)
        return fail(ErrorCode::Unsupported, "'{}' is not an archive this build can open", u8(file.filename()));
    auto archive = format->open(file);
    if (!archive)
        return std::unexpected(archive.error());
    m_content = &content;
    if (m_backupRoot.empty())
        m_backupRoot = file.parent_path();

    std::error_code ec;
    VfsNode* node = addChild(*m_root, u8(file.filename()), VfsNode::Kind::Archive);
    node->m_diskPath = file;
    node->m_packedSize = fs::file_size(file, ec);
    node->m_modified = diskTime(fs::directory_entry(file, ec));
    m_archives.push_back(std::move(*archive));
    MountReport report;
    Builder builder{.content = content, .options = m_options, .report = report, .archives = m_archives,
                    .unreadable = m_unreadable, .above = {}};
    builder.populate(*node, *m_archives.back());
    finalize(*m_root);
    return node;
}

Result<const VfsNode*> Vfs::mountFile(const fs::path& file, const ContentRegistry& content)
{
    std::error_code ec;
    const fs::directory_entry entry(file, ec);
    if (!entry.is_regular_file(ec))
        return fail(ErrorCode::NotFound, "'{}' isn't there", u8(file.filename()));
    m_content = &content;
    if (m_backupRoot.empty())
        m_backupRoot = file.parent_path();
    MountReport report;
    Builder builder{.content = content, .options = m_options, .report = report, .archives = m_archives,
                    .unreadable = m_unreadable, .above = {}};
    const VfsNode* node = builder.addFile(*m_root, entry);
    finalize(*m_root);
    return node;
}

Result<ByteBuffer> Vfs::readBackup(const VfsNode& node, const ContentRegistry& content) const
{
    if (!node.isFile())
        return fail(ErrorCode::InvalidFormat, "'{}' is not a file", node.name());
    const fs::path target = editTarget(node);
    const fs::path backup = findBackup(target, m_backupRoot);
    if (backup.empty())
        return fail(ErrorCode::NotFound, "'{}' has no backup", u8(target.filename()));
    if (!node.archive())
        return readFile(backup);
    // The backup is a copy of the archive: open it the way the archive itself opens.
    const ArchiveFormat* format = content.findArchiveFormat(target);
    if (!format)
        return fail(ErrorCode::Unsupported, "can't open the backup of '{}'", u8(target.filename()));
    auto original = format->open(backup);
    if (!original)
        return std::unexpected(original.error());
    // Down to the file: through the archives it lies in, the outermost first.
    std::vector<std::string> way{toLower(node.archive()->entries()[node.entryIndex()].path)};
    for (const VfsNode* inner = node.container(); inner; inner = inner->container())
        if (const VfsNode* around = inner->container())
            way.insert(way.begin(), toLower(around->archive()->entries()[inner->entryIndex()].path));
    std::vector<std::unique_ptr<Archive>> archives;
    archives.push_back(std::move(*original));
    for (std::size_t step = 0; step < way.size(); ++step) {
        const Archive& archive = *archives.back();
        const auto entries = archive.entries();
        const auto it = std::ranges::find_if(entries, [&](const ArchiveEntry& e) { return toLower(e.path) == way[step]; });
        if (it == entries.end())
            return fail(ErrorCode::NotFound, "'{}' isn't in the backup of '{}'", node.name(), u8(target.filename()));
        const auto index = static_cast<std::size_t>(it - entries.begin());
        if (step + 1 == way.size())
            return archive.read(index);
        auto nested = archive.openNested(index);
        if (!nested || !*nested)
            return fail(ErrorCode::InvalidFormat, "can't open '{}' in the backup of '{}'", it->path,
                        u8(target.filename()));
        archives.push_back(std::move(*nested));
    }
    return fail(ErrorCode::NotFound, "'{}' isn't in the backup", node.name());
}

Result<ByteBuffer> Vfs::read(const VfsNode& node, std::uint64_t limit) const
{
    if (node.isBundle())
        return node.isNestedArchive() ? readWhole(node) : readFile(node.diskPath(), limit);
    if (!node.isFile())
        return fail(ErrorCode::InvalidFormat, "'{}' is not a file", node.name());
    if (node.archive())
        return node.archive()->read(node.entryIndex());
    return readFile(node.diskPath(), limit);
}

Result<ByteBuffer> Vfs::readStart(const VfsNode& node, std::size_t count) const
{
    if (!node.isReadable())
        return fail(ErrorCode::InvalidFormat, "'{}' is not a file", node.name());
    if (const VfsNode* around = node.container())
        return around->archive()->readStart(node.entryIndex(), count);
    return readFile(node.diskPath(), count);
}

std::vector<const VfsNode*> Vfs::findAllByName(std::string_view name) const
{
    using Entry = std::pair<std::size_t, const VfsNode*>;
    constexpr std::hash<std::string> kHash;
    std::call_once(*m_namesOnce, [&] {
        for (const VfsNode* file : collectFiles(*m_root))
            m_names.emplace_back(kHash(toLower(file->name())), file);
        std::ranges::sort(m_names, {}, &Entry::first);
    });
    const std::string wanted = toLower(name);
    std::vector<std::pair<int, const VfsNode*>> found;
    for (const auto& [hash, file] : std::ranges::equal_range(m_names, kHash(wanted), {}, &Entry::first))
        if (toLower(file->name()) == wanted)
            found.emplace_back(m_options.loadOrder ? m_options.loadOrder(file->virtualPath()) : 0, file);
    std::ranges::stable_sort(found, {}, &std::pair<int, const VfsNode*>::first);
    std::vector<const VfsNode*> out;
    for (const auto& [order, file] : found)
        out.push_back(file);
    return out;
}

const VfsNode* Vfs::findByName(std::string_view name) const
{
    const auto all = findAllByName(name);
    return all.empty() ? nullptr : all.back();
}

HashToolContext Vfs::hashToolContext() const
{
    // The archives in the tree (the game folder itself counts for loose files).
    const auto archives = [this] {
        std::vector<const VfsNode*> out{m_root.get()};
        std::vector<const VfsNode*> stack{m_root.get()};
        while (!stack.empty()) {
            const VfsNode* n = stack.back();
            stack.pop_back();
            for (const auto& child : n->children()) {
                if (child->kind() == VfsNode::Kind::Archive)
                    out.push_back(child.get());
                else if (child->kind() == VfsNode::Kind::Folder)
                    stack.push_back(child.get());
            }
        }
        return out;
    };
    HashToolContext context;
    context.readFolder = [this, archives](std::string_view folder) {
        std::vector<DecompileContext::File> files;
        for (const VfsNode* archive : archives()) {
            auto found = decompileContext(*archive).readFolder(folder);
            std::ranges::move(found, std::back_inserter(files));
        }
        return files;
    };
    // The paths of everything in `top` except what its archives hold.
    const auto addPaths = [](const VfsNode* top, std::vector<std::string>& paths) {
        std::vector<const VfsNode*> stack{top};
        while (!stack.empty()) {
            const VfsNode* n = stack.back();
            stack.pop_back();
            for (const auto& child : n->children()) {
                paths.push_back(child->pathRelativeTo(top));
                if (child->kind() == VfsNode::Kind::Folder)
                    stack.push_back(child.get());
            }
        }
    };
    context.archivePaths = [archives, addPaths] {
        std::vector<std::string> paths;
        for (const VfsNode* archive : archives())
            if (archive->kind() == VfsNode::Kind::Archive)
                addPaths(archive, paths);
        return paths;
    };
    context.loosePaths = [this, addPaths] {
        std::vector<std::string> paths;
        addPaths(m_root.get(), paths);
        return paths;
    };
    return context;
}

DecompileContext Vfs::decompileContext(const VfsNode& node) const
{
    const VfsNode* base = &node;
    while (base->parent() && base->kind() != VfsNode::Kind::Archive)
        base = base->parent();
    const auto whole = [this](const VfsNode* file) -> std::optional<DecompileContext::File> {
        auto data = file && file->isFile() ? read(*file) : Result<ByteBuffer>(std::unexpected(Error{}));
        if (!data)
            return std::nullopt;
        return DecompileContext::File{file->name(), std::move(*data), file->virtualPath()};
    };
    DecompileContext context;
    context.fileName = node.name();
    context.readFolder = [base, whole](std::string_view folder) {
        std::vector<DecompileContext::File> files;
        const VfsNode* current = base;
        for (const auto part : std::views::split(folder, '/')) {
            const std::string_view name(part.begin(), part.end());
            if (name.empty())
                continue;
            current = current->child(name);
            if (!current)
                return files;
        }
        for (const auto& child : current->children())
            if (auto file = whole(child.get()))
                files.push_back(std::move(*file));
        return files;
    };
    context.findFile = [this, whole](std::string_view name) { return whole(findByName(name)); };
    context.findFiles = [this, whole](std::string_view name) {
        std::vector<DecompileContext::File> files;
        for (const VfsNode* found : findAllByName(name))
            if (auto file = whole(found))
                files.push_back(std::move(*file));
        return files;
    };
    context.openFiles = [this](std::string_view name) {
        std::vector<std::shared_ptr<const ByteSource>> files;
        for (const VfsNode* found : findAllByName(name))
            if (auto file = found->isFile() ? source(*found) : fail(ErrorCode::NotFound, "no file"))
                files.push_back(std::move(*file));
        return files;
    };
    context.readSibling = [folder = node.parent(), whole](std::string_view name) {
        return whole(folder ? folder->child(name) : nullptr);
    };
    return context;
}

Result<std::shared_ptr<const ByteSource>> Vfs::source(const VfsNode& node)
{
    if (!node.isReadable())
        return fail(ErrorCode::InvalidFormat, "'{}' is not a file", node.name());
    if (const VfsNode* around = node.container())
        return around->archive()->openEntry(node.entryIndex());
    return fileSource(node.diskPath());
}

std::vector<const VfsNode*> Vfs::collectReadable(const VfsNode& node)
{
    std::vector<const VfsNode*> out;
    std::vector<const VfsNode*> stack{&node};
    while (!stack.empty()) {
        const VfsNode* n = stack.back();
        stack.pop_back();
        if (n->isReadable())
            out.push_back(n);
        for (const auto& child : n->children() | std::views::reverse)
            stack.push_back(child.get());
    }
    return out;
}

std::vector<const VfsNode*> Vfs::collectFiles(const VfsNode& node)
{
    auto files = collectReadable(node);
    std::erase_if(files, [](const VfsNode* n) { return !n->isFile(); });
    return files;
}

bool Vfs::canReplace(const VfsNode& node) noexcept
{
    if (!node.isFile())
        return false;
    if (node.archive())
        return node.archive()->canReplace();
    return !node.diskPath().empty();
}

std::string Vfs::lockReason(const VfsNode& node)
{
    const VfsNode* archive = node.kind() == VfsNode::Kind::Archive ? &node : node.container();
    return archive && archive->archive() ? archive->archive()->lockReason() : std::string();
}

fs::path Vfs::editTarget(const VfsNode& node)
{
    if (node.archive())
        return node.archive()->path();
    return node.diskPath();
}

Result<ReplaceReport> Vfs::replace(const VfsNode& node, ByteSpan data) const
{
    if (const std::string lock = lockReason(node); !lock.empty())
        return fail(ErrorCode::Unsupported, "{}", lock);
    if (!canReplace(node))
        return fail(ErrorCode::Unsupported, "'{}' cannot be replaced", node.name());

    const ScopedWritable writable(editTarget(node)); // game files are often read-only
    if (!writable.status())
        return std::unexpected(writable.status().error());

    Result<ReplaceReport> report = ReplaceReport{};
    if (node.archive()) {
        report = node.archive()->replace(node.entryIndex(), data);
    } else if (auto written = replaceFile(node.diskPath(), data); written) {
        report->storage = "loose file";
        report->storedSize = data.size();
        if (m_content)
            for (const fs::path& list : m_content->keepLists(std::span(&node.diskPath(), 1), report->warnings))
                report->along.push_back(u8(list.filename()));
    } else {
        return std::unexpected(written.error());
    }
    if (report)
        report->backup = findBackup(editTarget(node), m_backupRoot);
    return report;
}

bool Vfs::canChange(const VfsNode& node) noexcept
{
    const VfsNode* archive = node.kind() == VfsNode::Kind::Archive ? &node : node.container();
    return archive && archive->archive() && archive->archive()->canChange();
}

Result<ReplaceReport> Vfs::change(const VfsNode& folder, std::vector<ArchiveChange> changes) const
{
    const VfsNode* archive = folder.kind() == VfsNode::Kind::Archive ? &folder : folder.container();
    if (!archive || !canChange(folder))
        return fail(ErrorCode::Unsupported, "'{}' can't be changed", folder.name());
    if (&folder != archive)
        for (ArchiveChange& change : changes)
            change.path = folder.pathRelativeTo(archive) + '/' + change.path;

    const ScopedWritable writable(archive->diskPath());
    if (!writable.status())
        return std::unexpected(writable.status().error());
    auto report = archive->archive()->change(changes);
    if (report)
        report->backup = findBackup(archive->diskPath(), m_backupRoot);
    return report;
}

ArchiveChange Vfs::renaming(const VfsNode& node, std::string name)
{
    return {.kind = ArchiveChange::Kind::Rename, .path = node.name(), .name = std::move(name), .data = {}};
}

ArchiveChange Vfs::removing(const VfsNode& node)
{
    return {.kind = ArchiveChange::Kind::Remove, .path = node.name(), .name = {}, .data = {}};
}

Result<ByteBuffer> Vfs::readWhole(const VfsNode& node)
{
    if (node.kind() == VfsNode::Kind::Folder)
        return fail(ErrorCode::InvalidFormat, "'{}' is a folder", node.name());
    if (node.kind() == VfsNode::Kind::File && node.archive())
        return node.archive()->read(node.entryIndex());
    if (const VfsNode* around = node.container())
        return around->archive()->read(node.entryIndex());
    return readFile(node.diskPath());
}

fs::path sanitizeRelativePath(std::string_view path)
{
    fs::path out;
    for (auto part : path | std::views::split('/')) {
        std::string name(part.begin(), part.end());
        // What Windows doesn't take in a name. (Other systems do, but the files may well go on to one.)
        for (char& c : name)
            if (static_cast<unsigned char>(c) < 32 || std::string_view("\\:*?\"<>|").contains(c))
                c = '_';
        if (name.empty() || name == "." || name == "..")
            continue;
        out /= fs::path(std::u8string(reinterpret_cast<const char8_t*>(name.data()), name.size()));
    }
    return out;
}

fs::path textPath(const VfsNode& node, fs::path path)
{
    const auto isNamesake = [stem = toLower(node.name().substr(0, node.name().rfind('.'))), &node](const auto& other) {
        return other.get() != &node && other->isFile()
               && toLower(other->name().substr(0, other->name().rfind('.'))) == stem;
    };
    if (node.parent() && std::ranges::any_of(node.parent()->children(), isNamesake))
        path += ".txt";
    else
        path.replace_extension(".txt");
    return path;
}

} // namespace viewer
