#include "viewer/core/Trash.hpp"

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

#include <string>

namespace viewer {

Result<void> moveToTrash(const std::filesystem::path& path)
{
#ifdef _WIN32
    std::error_code error;
    const std::filesystem::path whole = std::filesystem::absolute(path, error).make_preferred();
    if (error || !std::filesystem::exists(whole, error))
        return fail(ErrorCode::NotFound, "it isn't there");
    // Without a Recycle Bin, Windows would delete it for good.
    SHQUERYRBINFO bin{};
    bin.cbSize = sizeof(bin);
    if (::SHQueryRecycleBinW(whole.root_path().c_str(), &bin) != S_OK)
        return fail(ErrorCode::Unsupported, "there is no Recycle Bin on this disk");
    std::wstring from = whole.wstring();
    from.push_back(L'\0'); // (it takes a list, which ends with an empty name)
    SHFILEOPSTRUCTW work{};
    work.wFunc = FO_DELETE;
    work.pFrom = from.c_str();
    work.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    if (::SHFileOperationW(&work) != 0 || work.fAnyOperationsAborted || std::filesystem::exists(whole, error))
        return fail(ErrorCode::Io, "it can't be put into the Recycle Bin. Is a program or the game using it?");
    return {};
#else
    (void)path;
    return fail(ErrorCode::Unsupported, "there is no Recycle Bin here");
#endif
}

} // namespace viewer
