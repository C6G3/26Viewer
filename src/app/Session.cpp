#include "Session.hpp"

#include "QtConvert.hpp"

#include <atomic>

namespace viewer::app {

namespace {

/// What the tree shows of something that was opened: an archive on its own is shown itself, not the unnamed folder around it.
const VfsNode& topOf(const Vfs& vfs)
{
    const auto& children = vfs.root().children();
    return vfs.directory().empty() && children.size() == 1 && children.front()->isContainer() ? *children.front() : vfs.root();
}

/// An archive with what it holds, or any other file.
Result<const VfsNode*> mount(Vfs& vfs, const std::filesystem::path& file, const ContentRegistry& content)
{
    return content.findArchiveFormat(file) ? vfs.mountArchive(file, content) : vfs.mountFile(file, content);
}

} // namespace

QString Session::title() const
{
    if (game)
        return toQString(game->info().title);
    return toQString(source.filename());
}

const VfsNode& Session::top() const
{
    return topOf(vfs);
}

bool Session::isBeingRead() const noexcept
{
    if (reading.use_count() > 1)
        return true;
    std::atomic_thread_fence(std::memory_order_acquire); // what the jobs did is done
    return false;
}

std::shared_ptr<const void> Session::keep(const VfsNode* node) const
{
    const VfsNode* root = node;
    while (root && root->parent())
        root = root->parent();
    for (const auto& extra : extras)
        if (root == &extra->vfs->root())
            return std::make_shared<const std::pair<std::shared_ptr<const char>, std::shared_ptr<Extra>>>(reading, extra);
    return reading;
}

std::vector<std::filesystem::path> Session::extraSources() const
{
    std::vector<std::filesystem::path> sources;
    for (const auto& extra : extras)
        sources.push_back(extra->source);
    return sources;
}

std::unique_ptr<Session> openGameSession(const Game& game, const std::filesystem::path& directory)
{
    auto session = std::make_unique<Session>();
    session->game = &game;
    session->source = directory;
    registerBuiltinContent(session->content);
    game.registerContent(session->content);

    MountOptions options;
    options.ignoredDirectories = game.ignoredDirectories();
    options.loadOrder = [&game](std::string_view path) { return game.loadOrder(path); };
    session->report = session->vfs.mountDirectory(directory, session->content, options);
    return session;
}

Result<std::unique_ptr<Session>> openArchiveSession(const GameRegistry& games, const std::filesystem::path& file)
{
    auto session = std::make_unique<Session>();
    session->source = file;
    registerBuiltinContent(session->content);
    for (const auto& g : games.games())
        g->registerContent(session->content);

    auto node = mount(session->vfs, file, session->content);
    if (!node)
        return std::unexpected(node.error());
    session->report.archives = session->vfs.archiveCount();
    session->report.files = (*node)->fileCount();
    return session;
}

std::unique_ptr<Session> openFolderSession(const GameRegistry& games, const std::filesystem::path& directory)
{
    auto session = std::make_unique<Session>();
    session->source = directory;
    registerBuiltinContent(session->content);
    for (const auto& g : games.games())
        g->registerContent(session->content);
    session->report = session->vfs.mountDirectory(directory, session->content);
    return session;
}

Result<std::unique_ptr<Session::Extra>> mountExtra(const ContentRegistry& content, const std::filesystem::path& source)
{
    auto extra = std::make_unique<Session::Extra>();
    extra->source = source;
    extra->vfs = std::make_unique<Vfs>();
    std::error_code ec;
    if (std::filesystem::is_directory(source, ec)) {
        extra->report = extra->vfs->mountDirectory(source, content);
        extra->top = &extra->vfs->root();
        return extra;
    }
    auto node = mount(*extra->vfs, source, content);
    if (!node)
        return std::unexpected(node.error());
    extra->report.archives = extra->vfs->archiveCount();
    extra->report.files = (*node)->fileCount();
    extra->top = &topOf(*extra->vfs);
    return extra;
}

} // namespace viewer::app
