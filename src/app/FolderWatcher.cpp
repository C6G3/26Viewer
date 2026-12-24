#include "FolderWatcher.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <utility>

#ifdef _WIN32
#include <QWinEventNotifier>
#include <windows.h>
#endif

namespace viewer::app {

namespace {

constexpr qint64 kQuiet = 400;    ///< Milliseconds without another change before it is reported...
constexpr qint64 kLongest = 3000; ///< ...but no later than this: a program may write to its log all the time.

} // namespace

#ifdef _WIN32

/// One folder with a request to Windows that is answered at the next change, and then made again.
struct FolderWatcher::Watch {
    Watch(FolderWatcher& owner, Folder what) : folder(std::move(what)), m_owner(owner)
    {
        m_handle = CreateFileW(folder.path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (m_handle == INVALID_HANDLE_VALUE)
            return;
        m_request.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        m_answered = std::make_unique<QWinEventNotifier>(m_request.hEvent);
        connect(m_answered.get(), &QWinEventNotifier::activated, &owner, [this] { onAnswer(); });
        ask();
    }
    ~Watch()
    {
        m_answered.reset();
        if (m_asked) { // Windows writes into the buffer until the request is really over
            DWORD bytes = 0;
            CancelIoEx(m_handle, &m_request);
            GetOverlappedResult(m_handle, &m_request, &bytes, TRUE);
        }
        if (m_request.hEvent)
            CloseHandle(m_request.hEvent);
        if (m_handle != INVALID_HANDLE_VALUE)
            CloseHandle(m_handle);
    }
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

    const Folder folder;

private:
    void ask()
    {
        constexpr DWORD kWhat = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE
                                | FILE_NOTIFY_CHANGE_LAST_WRITE;
        ResetEvent(m_request.hEvent);
        m_asked = ReadDirectoryChangesW(m_handle, m_buffer.data(), static_cast<DWORD>(m_buffer.size() * sizeof(DWORD)),
                                        folder.withSubfolders, kWhat, nullptr, &m_request, nullptr);
    }

    void onAnswer()
    {
        m_asked = false;
        DWORD bytes = 0;
        if (!GetOverlappedResult(m_handle, &m_request, &bytes, FALSE)) {
            m_answered->setEnabled(false); // the folder itself is gone
            m_owner.m_changes.lost.insert(folder.path);
        } else if (bytes == 0) { // more than fits into the buffer
            m_owner.m_changes.lost.insert(folder.path);
            ask();
        } else {
            read();
            ask();
        }
        m_owner.noteChange();
    }

    void read()
    {
        const auto* at = reinterpret_cast<const char*>(m_buffer.data());
        for (;;) {
            const auto* info = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(at);
            const std::filesystem::path changed =
                folder.path / std::wstring(info->FileName, info->FileNameLength / sizeof(WCHAR));
            std::filesystem::path around = changed.parent_path();
            // A folder counts as modified whenever something in it changes, and that is reported as well.
            std::error_code ec;
            const bool isEcho = info->Action == FILE_ACTION_MODIFIED && !m_owner.m_changes.folders.contains(around)
                                && std::filesystem::is_directory(changed, ec);
            if (!isEcho)
                m_owner.m_changes.folders.insert(std::move(around));
            if (info->NextEntryOffset == 0)
                break;
            at += info->NextEntryOffset;
        }
    }

    FolderWatcher& m_owner;
    HANDLE m_handle = INVALID_HANDLE_VALUE;
    OVERLAPPED m_request{};
    bool m_asked = false;
    std::unique_ptr<QWinEventNotifier> m_answered;
    std::array<DWORD, 16 * 1024> m_buffer{}; // 64 KiB, the most that network drives allow
};

#else

struct FolderWatcher::Watch {
    Watch(FolderWatcher&, Folder what) : folder(std::move(what)) {}
    const Folder folder;
};

#endif

FolderWatcher::FolderWatcher(QObject* parent) : QObject(parent)
{
    m_quiet.setSingleShot(true);
    connect(&m_quiet, &QTimer::timeout, this, &FolderWatcher::changed);
}

FolderWatcher::~FolderWatcher() = default;

void FolderWatcher::watch(const std::vector<Folder>& folders)
{
    std::erase_if(m_watches, [&](const auto& watch) { return std::ranges::find(folders, watch->folder) == folders.end(); });
    for (const Folder& folder : folders)
        if (std::ranges::find(m_watches, folder, [](const auto& watch) { return watch->folder; }) == m_watches.end())
            m_watches.push_back(std::make_unique<Watch>(*this, folder));
    if (m_watches.empty()) {
        m_quiet.stop();
        m_changes = {};
    }
}

FolderWatcher::Changes FolderWatcher::take()
{
    return std::exchange(m_changes, {});
}

void FolderWatcher::noteChange()
{
    if (!m_quiet.isActive())
        m_since.start();
    m_quiet.start(static_cast<int>(std::clamp<qint64>(kLongest - m_since.elapsed(), 0, kQuiet)));
}

} // namespace viewer::app
