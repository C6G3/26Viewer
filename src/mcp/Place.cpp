#include "Place.hpp"

#include "games/GameModules.hpp"
#include "viewer/core/RandomAccessFile.hpp"
#include "viewer/core/Text.hpp"

#include <algorithm>
#include <format>
#include <ranges>

namespace viewer::mcp {

namespace fs = std::filesystem;

std::string utf8(const fs::path& path)
{
    const auto s = path.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}

fs::path pathOf(std::string_view utf8)
{
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

bool passes(std::string_view path, std::string_view filter)
{
    const std::string where = toLower(path), pieces = toLower(filter);
    std::size_t at = 0;
    for (const auto part : std::views::split(pieces, '*')) {
        const std::string_view piece(part.begin(), part.end());
        at = where.find(piece, at);
        if (at == std::string::npos)
            return false;
        at += piece.size();
    }
    return true;
}

Place::Place(fs::path target) : m_target(std::move(target))
{
    registerBuiltinGames(m_games);
    registerBuiltinContent(m_content);
    std::error_code ec;
    if (fs::is_directory(m_target, ec))
        m_game = m_games.detect(m_target);
    if (m_game)
        m_game->registerContent(m_content);
    else
        for (const auto& game : m_games.games())
            game->registerContent(m_content);
}

void Place::reload()
{
    m_texts.clear();
    m_textBytes = 0;
    m_binaries.clear();
    m_folders.clear();
    if (!m_mountError.empty())
        m_vfs.reset(); // it may open now
    if (!m_vfs)
        return;
    VfsListener nobody;
    (void)m_vfs->update(m_vfs->look(m_vfs->root(), m_content), nobody);
    m_content.forgetGameFiles();
}

void Place::open() const
{
    if (m_vfs)
        return;
    m_vfs = std::make_unique<Vfs>();
    m_mountError.clear();
    std::error_code ec;
    if (fs::is_directory(m_target, ec)) {
        MountOptions mo;
        if (m_game) {
            mo.ignoredDirectories = m_game->ignoredDirectories();
            mo.loadOrder = [game = m_game](std::string_view path) { return game->loadOrder(path); };
        }
        (void)m_vfs->mountDirectory(m_target, m_content, mo);
        return;
    }
    if (!fs::exists(m_target, ec)) {
        m_mountError = std::format("{} doesn't exist", utf8(m_target));
        return;
    }
    for (fs::path dir = fs::absolute(m_target, ec).parent_path(); !dir.empty(); dir = dir.parent_path()) {
        if (m_games.detect(dir)) {
            m_vfs->setBackupRoot(dir);
            break;
        }
        if (dir == dir.parent_path())
            break;
    }
    if (auto r = m_vfs->mountArchive(m_target, m_content); !r)
        m_mountError = r.error().message;
}

Result<const VfsNode*> Place::find(std::string_view raw, bool folders) const
{
    std::string path(raw);
    std::ranges::replace(path, '\\', '/');
    while (!path.empty() && path.front() == '/')
        path.erase(path.begin());
    while (!path.empty() && path.back() == '/')
        path.pop_back();
    const VfsNode* node = &vfs().root();
    if (path.empty())
        return node;
    for (const auto part : std::views::split(path, '/')) {
        const std::string name = toLower(std::string_view(part.begin(), part.end()));
        const VfsNode* next = nullptr;
        for (const auto& child : node->children())
            if (toLower(child->name()) == name)
                next = child.get();
        node = next;
        if (!node)
            break;
    }
    if (node && (folders || node->isReadable()))
        return node;
    // The end of a path: "dodge_viperacr_stock.model", "xt/amax.bin", "root.pak".
    const std::string tail = "/" + toLower(path);
    std::vector<const VfsNode*> hits;
    std::vector<const VfsNode*> stack{&vfs().root()};
    while (!stack.empty()) {
        const VfsNode* n = stack.back();
        stack.pop_back();
        if ((folders || n->isReadable()) && ("/" + toLower(n->virtualPath())).ends_with(tail))
            hits.push_back(n);
        for (const auto& child : n->children() | std::views::reverse)
            stack.push_back(child.get());
    }
    if (hits.size() == 1)
        return hits.front();
    if (hits.empty())
        return fail(ErrorCode::NotFound, "no file{} '{}' (use list_files to see the paths)",
                    folders ? " or folder" : "", raw);
    // Games with updates and mods have a file in several places and use one of them.
    std::string used;
    if (m_game) {
        const auto order = [this](const VfsNode* n) { return m_game->loadOrder(n->virtualPath()); };
        std::ranges::stable_sort(hits, std::ranges::greater{}, order);
        if (order(hits[0]) > order(hits[1]))
            used = "\nThe game uses the first one.";
    }
    std::string list;
    for (std::size_t i = 0; i < hits.size() && i < 12; ++i)
        list += "\n  " + hits[i]->virtualPath();
    return fail(ErrorCode::InvalidFormat, "'{}' could be {} different ones; give more of the path:{}{}", raw,
                hits.size(), list, used);
}

std::string Place::typeOf(const VfsNode& file) const
{
    const FileTypeInfo* t = m_content.fileTypes().find(extensionOf(file.name()));
    return t ? t->description : std::string();
}

DecompileContext Place::contextFor(const VfsNode& file)
{
    DecompileContext context = vfs().decompileContext(file);
    const VfsNode* archive = &file;
    while (archive->parent() && archive->kind() != VfsNode::Kind::Archive)
        archive = archive->parent();
    context.readFolder = [this, archive, read = std::move(context.readFolder)](std::string_view folder) {
        auto key = std::pair(archive, toLower(folder));
        auto it = m_folders.find(key);
        if (it == m_folders.end())
            it = m_folders.emplace(std::move(key), read(folder)).first;
        return it->second;
    };
    if (m_missingFrom) {
        const auto game = [this] { // (opened only now)
            const Vfs& files = m_missingFrom->vfs();
            return files.decompileContext(files.root());
        };
        context.findFile = [own = std::move(context.findFile), game](std::string_view name) {
            auto found = own(name);
            return found ? std::move(found) : game().findFile(name);
        };
        context.findFiles = [own = std::move(context.findFiles), game](std::string_view name) {
            auto found = own(name);
            return found.empty() ? game().findFiles(name) : std::move(found);
        };
    }
    return context;
}

Result<std::optional<std::string>> Place::textOf(const VfsNode& file)
{
    const std::string key = file.virtualPath();
    if (const auto it = m_texts.find(key); it != m_texts.end())
        return std::optional<std::string>(it->second);
    if (m_binaries.contains(key))
        return std::optional<std::string>();
    const std::string ext = extensionOf(file.name());
    // Big files (level streams are hundreds of MB) are only read whole when
    // their start says they are text or game data.
    constexpr std::uint64_t kBig = 16 * 1024 * 1024;
    if (file.size() > kBig) {
        auto head = vfs().read(file, 64 * 1024);
        if (!head)
            return std::unexpected(head.error());
        if (!m_content.findDecompiler(ext, *head) && !looksLikeText(file, *head)) {
            m_binaries.insert(key);
            return std::optional<std::string>();
        }
    }
    auto data = vfs().read(file);
    if (!data)
        return std::unexpected(data.error());
    std::optional<std::string> text;
    if (const TextDecompiler* d = m_content.findDecompiler(ext, *data)) {
        auto t = d->decompileWith(*data, contextFor(file));
        if (!t)
            return std::unexpected(t.error());
        text = std::move(*t);
    } else if (looksLikeText(file, *data)) {
        if (auto doc = decodeText(*data))
            text = std::move(doc->text);
    }
    if (!text) {
        m_binaries.insert(key);
        return text;
    }
    constexpr std::size_t kMostText = 200 * 1024 * 1024; // a whole game's texts would fill the memory
    if (m_textBytes + text->size() > kMostText) {
        m_texts.clear();
        m_textBytes = 0;
    }
    m_textBytes += text->size();
    m_texts.emplace(key, *text);
    return text;
}

Result<Mesh> Place::meshOf(const VfsNode& file)
{
    auto data = vfs().read(file);
    if (!data)
        return std::unexpected(data.error());
    const MeshDecoder* decoder = m_content.findMeshDecoder(extensionOf(file.name()), *data);
    if (!decoder)
        return fail(ErrorCode::Unsupported, "{} isn't a model 26Viewer reads", file.virtualPath());
    return decoder->decodeWith(*data, contextFor(file));
}

bool Place::looksLikeText(const VfsNode& file, ByteSpan data) const
{
    const FileTypeInfo* t = m_content.fileTypes().find(extensionOf(file.name()));
    if (t && t->category == FileCategory::Text)
        return true;
    const std::size_t n = std::min<std::size_t>(data.size(), 4096);
    if (n == 0)
        return false;
    std::size_t odd = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto c = std::to_integer<unsigned char>(data[i]);
        if (c == 0)
            return false;
        odd += c < 0x09 || (c > 0x0D && c < 0x20);
    }
    return odd * 50 < n;
}

} // namespace viewer::mcp
