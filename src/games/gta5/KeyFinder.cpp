#include "KeyFinder.hpp"

#include "Embedded.hpp"

#include "viewer/core/Compression.hpp"
#include "viewer/core/Hash.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <bitset>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace viewer::games::gta5 {

namespace fs = std::filesystem;

namespace {

/// The SHA-1 of the game's AES key. It hasn't changed since the game came out.
constexpr std::array<std::uint8_t, 20> kKeyDigest{0xA0, 0x79, 0x61, 0x28, 0xA7, 0x75, 0x72, 0x0A, 0xC2, 0x04,
                                                  0xD9, 0x81, 0x9F, 0x68, 0xC1, 0x72, 0xE3, 0x95, 0x2C, 0x6D};
constexpr std::size_t kKeySize = 32;
constexpr std::size_t kKeyAlignment = 8;

/// A key looks like noise: hardly any of its bytes occur twice. Code and tables don't, which saves
/// hashing most of the program.
bool looksLikeKey(ByteSpan bytes) noexcept
{
    std::bitset<256> seen;
    for (const std::byte b : bytes)
        seen.set(std::to_integer<std::size_t>(b));
    return seen.count() >= 26;
}

/// The keys found so far, by the program they came from.
struct Found {
    std::mutex mutex;
    std::map<fs::path, std::shared_ptr<const GameKeys>> byProgram;
    std::shared_ptr<const GameKeys> latest;
};

Found& found()
{
    static Found instance;
    return instance;
}

Result<std::shared_ptr<const GameKeys>> keysOf(const fs::path& program)
{
    if (const auto known = found().byProgram.find(program); known != found().byProgram.end()) {
        found().latest = known->second;
        return known->second;
    }
    const auto bytes = readFile(program);
    if (!bytes)
        return std::unexpected(bytes.error());
    const auto key = findKey(*bytes);
    if (!key)
        return fail(ErrorCode::NotFound,
                    "the key of the game's archives isn't in {}: an unknown version, or a damaged file",
                    reinterpret_cast<const char*>(program.filename().u8string().c_str()));
    auto keys = unlockTables(*key, embedded::cipherTables());
    if (!keys)
        return std::unexpected(keys.error());
    auto shared = std::make_shared<const GameKeys>(std::move(*keys));
    found().byProgram.emplace(program, shared);
    found().latest = shared;
    return shared;
}

#ifdef _WIN32
std::optional<fs::path> registryFolder(const wchar_t* key, const wchar_t* value)
{
    std::wstring text(1024, L'\0');
    auto size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    if (::RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, nullptr, text.data(),
                       &size) != ERROR_SUCCESS)
        return std::nullopt;
    text.resize(text.find(L'\0'));
    return text.empty() ? std::nullopt : std::optional<fs::path>(text);
}
#endif

} // namespace

std::optional<fs::path> gameProgram(const fs::path& folder)
{
    std::error_code ec;
    for (const char* name : {"GTA5.exe", "GTA5_Enhanced.exe"})
        if (fs::is_regular_file(folder / name, ec))
            return folder / name;
    return std::nullopt;
}

fs::path gameFolderAbove(const fs::path& path)
{
    std::error_code ec;
    for (fs::path folder = fs::absolute(path, ec); !folder.empty(); folder = folder.parent_path()) {
        if (gameProgram(folder))
            return folder;
        if (folder == folder.parent_path())
            break;
    }
    return {};
}

std::vector<fs::path> likelyGameFolders()
{
    std::vector<fs::path> folders;
#ifdef _WIN32
    static constexpr const wchar_t* kKeys[] = {L"SOFTWARE\\Rockstar Games\\Grand Theft Auto V",
                                               L"SOFTWARE\\Rockstar Games\\GTAV",
                                               L"SOFTWARE\\Rockstar Games\\Grand Theft Auto V Enhanced"};
    for (const wchar_t* key : kKeys)
        for (const wchar_t* value : {L"InstallFolder", L"InstallFolderSteam", L"InstallFolderEpic"})
            if (auto folder = registryFolder(key, value))
                folders.push_back(folder->filename() == "GTAV" ? folder->parent_path() : *folder);
#endif
    for (const char* folder : {"C:/Program Files/Rockstar Games/Grand Theft Auto V",
                               "C:/Program Files (x86)/Steam/steamapps/common/Grand Theft Auto V",
                               "C:/Program Files/Epic Games/GTAV",
                               "C:/Program Files/Rockstar Games/Grand Theft Auto V Enhanced"})
        folders.emplace_back(folder);
    return folders;
}

std::optional<Aes256::Key> findKey(ByteSpan program)
{
    if (program.size() < kKeySize)
        return std::nullopt;
    const std::size_t places = (program.size() - kKeySize) / kKeyAlignment + 1;
    const std::size_t workers = std::clamp<std::size_t>(std::thread::hardware_concurrency(), 1, 8);
    std::atomic<std::size_t> place{places};
    const auto search = [&](std::size_t first, std::size_t last) {
        for (std::size_t i = first; i < last && place.load(std::memory_order_relaxed) == places; ++i) {
            const ByteSpan candidate = program.subspan(i * kKeyAlignment, kKeySize);
            if (!looksLikeKey(candidate))
                continue;
            const auto digest = hash::sha1(candidate);
            if (std::ranges::equal(digest, kKeyDigest, {}, [](std::byte b) { return std::to_integer<std::uint8_t>(b); }))
                place = i;
        }
    };
    {
        std::vector<std::jthread> threads;
        for (std::size_t w = 0; w < workers; ++w)
            threads.emplace_back(search, places * w / workers, places * (w + 1) / workers);
    }
    if (place == places)
        return std::nullopt;
    Aes256::Key key;
    std::ranges::copy(program.subspan(place * kKeyAlignment, kKeySize), key.begin());
    return key;
}

Result<GameKeys> unlockTables(const Aes256::Key& key, ByteSpan locked)
{
    ByteBuffer data(locked.begin(), locked.end());
    Aes256(key).decrypt(data);

    GameKeys keys;
    keys.aes = key;
    const std::size_t expected = sizeof(keys.ng) + sizeof(keys.tables) + sizeof(keys.nameTable) + sizeof(keys.sound);
    if (data.size() < 4 || loadScalar<std::uint32_t>(data, 0) != expected)
        return fail(ErrorCode::InvalidFormat, "the key in the game's program doesn't open 26Viewer's tables");
    const auto plain = compression::inflateZlib(ByteSpan(data).subspan(4), expected);
    if (!plain)
        return std::unexpected(plain.error());

    std::size_t at = 0;
    for (auto& ng : keys.ng)
        for (auto& number : ng)
            number = loadScalar<std::uint32_t>(*plain, std::exchange(at, at + 4));
    for (auto& round : keys.tables)
        for (auto& table : round)
            for (auto& number : table)
                number = loadScalar<std::uint32_t>(*plain, std::exchange(at, at + 4));
    for (auto& number : keys.nameTable)
        number = std::to_integer<std::uint8_t>((*plain)[at++]);
    for (auto& number : keys.sound)
        number = loadScalar<std::uint32_t>(*plain, std::exchange(at, at + 4));
    return keys;
}

Result<std::shared_ptr<const GameKeys>> keysFor(const fs::path& path)
{
    const std::scoped_lock lock(found().mutex);
    if (const fs::path folder = gameFolderAbove(path); !folder.empty())
        return keysOf(*gameProgram(folder));
    if (found().latest)
        return found().latest;
    for (const fs::path& folder : likelyGameFolders())
        if (const auto program = gameProgram(folder))
            return keysOf(*program);
    return fail(ErrorCode::NotFound,
                "this archive is locked, and its key is in the game's own GTA5.exe: open your GTA V folder first");
}

} // namespace viewer::games::gta5
