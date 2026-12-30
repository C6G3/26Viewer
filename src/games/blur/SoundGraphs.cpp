#include "SoundGraphs.hpp"

#include "AudioEntity.hpp"

#include "viewer/core/Archive.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <utility>

namespace viewer::games::blur {

namespace {

constexpr std::string_view kLanguage = "[LNG]";
constexpr std::string_view kBank = ".baf";

/// "X.dat,Bank.baf,Other.baf,;", or "X.dat,nil,;" for a graph that needs none.
struct Line {
    std::string text;
    std::string graph; ///< In small letters.
    std::vector<std::string> banks;
};

std::vector<Line> linesOf(ByteSpan list)
{
    std::vector<Line> lines;
    std::string_view rest(reinterpret_cast<const char*>(list.data()), list.size());
    while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size());
        Line line;
        line.text = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        while (line.text.ends_with('\r'))
            line.text.pop_back();
        std::string word;
        for (const char c : line.text) {
            if (c != ',' && c != ';') {
                word += c;
                continue;
            }
            if (word.empty())
                continue;
            if (line.graph.empty())
                line.graph = toLower(word);
            else if (word != "nil")
                line.banks.push_back(word);
            word.clear();
        }
        lines.push_back(std::move(line));
    }
    return lines;
}

} // namespace

Result<std::vector<SoundPlayer>> playersOf(ByteSpan graph)
{
    const auto entity = parseAudioEntity(graph);
    if (!entity)
        return std::unexpected(entity.error());
    const ByteSpan pool = graph.subspan(entity->poolOffset);
    const auto textAt = [&](std::size_t place) {
        const auto offset = loadScalar<std::uint32_t>(graph, place);
        return offset < pool.size() ? std::string(cstringAt(pool, offset)) : std::string();
    };
    std::vector<SoundPlayer> players;
    for (std::size_t i = 0; i < entity->components.size(); ++i) {
        const AudioEntity::Component& component = entity->components[i];
        for (const std::size_t sound : component.soundNames)
            players.push_back({.name = component.name,
                               .bank = textAt(component.bankName),
                               .sound = textAt(sound),
                               .bankAt = component.bankName,
                               .soundAt = sound,
                               .component = i,
                               .channels = static_cast<std::uint16_t>(component.typeName.starts_with("Mono") ? 1 : 2),
                               .isLooping = component.typeName.contains("Looping")});
    }
    return players;
}

bool isForAllLanguages(std::string_view written) { return written.contains(kLanguage); }

bool isBankName(std::string_view written, std::string_view bank)
{
    const std::size_t language = written.find(kLanguage);
    if (language == std::string_view::npos)
        return toLower(written) == toLower(bank);
    const std::string before = toLower(written.substr(0, language)), after = toLower(written.substr(language + kLanguage.size()));
    const std::string name = toLower(bank);
    return name.size() == before.size() + 2 + after.size() && name.starts_with(before) && name.ends_with(after); // "en", "fr"…
}

Result<ByteBuffer> withNames(ByteSpan graph, const std::map<std::size_t, std::string>& names)
{
    const auto entity = parseAudioEntity(graph);
    if (!entity)
        return std::unexpected(entity.error());
    ByteBuffer out(graph.begin(), graph.end());
    for (const auto& [place, name] : names) {
        if (place + 4 > entity->poolOffset)
            return fail(ErrorCode::OutOfBounds, "there is no name at {:#x}", place);
        // The texts stand at the end of the file, one after the other. One that is there is used again.
        const ByteSpan pool = ByteSpan(out).subspan(entity->poolOffset);
        std::size_t offset = 0;
        while (offset < pool.size() && cstringAt(pool, offset) != name)
            offset += cstringAt(pool, offset).size() + 1;
        if (offset >= pool.size()) {
            offset = pool.size();
            out.append_range(asBytes(name));
            out.push_back(std::byte{0});
        }
        storeScalar(out, place, static_cast<std::uint32_t>(offset));
    }
    return out;
}

bool isGraphPath(std::string_view path)
{
    const std::string plain = toLower(normalizeArchivePath(path));
    const std::size_t folder = plain.rfind("audio/dat/");
    return folder != std::string::npos && (folder == 0 || plain[folder - 1] == '/') && plain.find('/', folder + 10) == std::string::npos
           && extensionOf(plain) == "dat";
}

bool isListPath(std::string_view path)
{
    return extensionOf(path) == "wbl";
}

std::map<std::string, std::vector<std::string>> readBankList(ByteSpan list)
{
    std::map<std::string, std::vector<std::string>> out;
    for (Line& line : linesOf(list)) {
        if (line.graph.empty())
            continue;
        for (std::string& bank : line.banks)
            if (toLower(bank).ends_with(kBank))
                bank.resize(bank.size() - kBank.size());
        out.insert_or_assign(line.graph, std::move(line.banks));
    }
    return out;
}

std::optional<ByteBuffer> listFollowing(ByteSpan list, const std::map<std::string, std::optional<ByteBuffer>>& graphs)
{
    const auto small = [](const std::string& text) { return toLower(text); };
    std::vector<Line> lines = linesOf(list);
    bool isChanged = false;
    for (const auto& [file, graph] : graphs) {
        const auto there = std::ranges::find(lines, toLower(file), &Line::graph);
        if (!graph) {
            if (there != lines.end()) {
                lines.erase(there);
                isChanged = true;
            }
            continue;
        }
        const auto players = playersOf(*graph);
        if (!players)
            continue; // (no graph after all)
        std::vector<std::string> banks;
        for (const SoundPlayer& player : *players)
            if (const std::string bank = player.bank + std::string(kBank); !player.bank.empty() && !std::ranges::contains(banks, toLower(bank), small))
                banks.push_back(bank);
        if (there != lines.end() && std::ranges::is_permutation(there->banks, banks, {}, small, small))
            continue;
        Line fresh;
        fresh.graph = toLower(file);
        fresh.text = there != lines.end() ? there->text.substr(0, there->text.find(',')) : file;
        for (const std::string& bank : banks.empty() ? std::vector<std::string>{"nil"} : banks)
            fresh.text += "," + bank;
        fresh.text += ",;";
        if (there != lines.end())
            *there = std::move(fresh);
        else
            lines.push_back(std::move(fresh));
        isChanged = true;
    }
    if (!isChanged)
        return std::nullopt;
    std::string text;
    for (const Line& line : lines)
        text += line.text + "\r\n";
    const ByteSpan bytes = asBytes(text);
    return ByteBuffer(bytes.begin(), bytes.end());
}

} // namespace viewer::games::blur
