#include "MusicList.hpp"

#include "AudioEntity.hpp"
#include "SoundGraphs.hpp"

#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <format>
#include <map>
#include <set>

namespace viewer::games::blur {

namespace {

// ---- The scripts of a graph ----------------------------------------------------------------------
//
// A script is a list of u32 words: an instruction and what it needs. Components are the upper half of a word.

constexpr std::uint32_t kSend = 0x1000;        ///< component, message
constexpr std::uint32_t kStore = 0x1002;       ///< component: gets the number that was pushed
constexpr std::uint32_t kPush = 0x1004;        ///< number
constexpr std::uint32_t kJumpIfEqual = 0x1101; ///< to a word of the script
constexpr std::uint32_t kJumpIfNot = 0x1102;
constexpr std::uint32_t kCall = 0x1200;        ///< component
constexpr std::uint32_t kEnd = 0x1202;
constexpr std::uint32_t kCompare = 0x1317;     ///< component, number

constexpr std::uint32_t kStart = 0; ///< Messages to something that plays.
constexpr std::uint32_t kStop = 1;

constexpr std::uint32_t kScript = 0xBD; ///< Types of components.
constexpr std::uint32_t kSelector = 0x21;
constexpr std::uint32_t kStereoOneShot = 0x3C;
constexpr std::size_t kHeader = 0x18;

struct Step {
    std::uint32_t code = 0;
    std::vector<std::uint32_t> words; ///< What it needs, but for a jump, which has a…
    std::size_t target = 0;           ///< …step to go to.

    [[nodiscard]] bool isJump() const noexcept { return code == kJumpIfEqual || code == kJumpIfNot; }
    [[nodiscard]] bool hasComponent() const noexcept { return code == kSend || code == kStore || code == kCall || code == kCompare; }
    [[nodiscard]] std::size_t component() const noexcept { return words.empty() ? 0 : words[0] >> 16; }
    [[nodiscard]] float number() const noexcept { return words.empty() ? 0.0f : std::bit_cast<float>(words.back()); }
    bool operator==(const Step&) const = default;
};
using Script = std::vector<Step>;

std::size_t wordsBehind(std::uint32_t code)
{
    switch (code) {
    case kSend:
    case kCompare: return 2;
    case kStore:
    case kPush:
    case kCall:
    case kJumpIfEqual:
    case kJumpIfNot: return 1;
    case kEnd: return 0;
    default: return std::string::npos;
    }
}

/// Nothing if it has something in it that isn't known.
std::optional<Script> readScript(ByteSpan graph, const AudioEntity::List& words)
{
    Script script;
    std::map<std::size_t, std::size_t> stepAt; // word -> step
    for (std::size_t at = 0; at < words.count;) {
        const auto word = [&](std::size_t i) { return loadScalar<std::uint32_t>(graph, words.first + 4 * i); };
        const std::size_t behind = wordsBehind(word(at));
        if (behind == std::string::npos || at + behind >= words.count)
            return std::nullopt;
        stepAt.emplace(at, script.size());
        Step step{.code = word(at), .words = {}, .target = 0};
        for (std::size_t i = 1; i <= behind; ++i)
            step.words.push_back(word(at + i));
        script.push_back(std::move(step));
        at += 1 + behind;
    }
    for (Step& step : script) {
        if (!step.isJump())
            continue;
        const auto target = stepAt.find(step.words[0]);
        if (target == stepAt.end())
            return std::nullopt;
        step.target = target->second;
        step.words.clear();
    }
    return script;
}

ByteBuffer writeScript(const Script& script)
{
    std::vector<std::uint32_t> places;
    std::uint32_t at = 0;
    for (const Step& step : script) {
        places.push_back(at);
        at += static_cast<std::uint32_t>(1 + (step.isJump() ? 1 : step.words.size()));
    }
    ByteBuffer out;
    const auto put = [&out](std::uint32_t word) {
        out.resize(out.size() + 4);
        storeScalar(out, out.size() - 4, word);
    };
    for (const Step& step : script) {
        put(step.code);
        if (step.isJump())
            put(places[step.target]);
        for (const std::uint32_t word : step.words)
            put(word);
    }
    return out;
}

/// A choice between things that are counted: "is it 5? go there. Is it 6? go there", one for every song.
struct Choice {
    std::size_t first = 0; ///< Its first step. Each case has two: the comparison and the jump.
    std::size_t cases = 0;
};

std::vector<Choice> choicesOf(const Script& script, std::size_t cases)
{
    std::vector<Choice> out;
    for (std::size_t i = 0; i + 1 < script.size();) {
        std::size_t count = 0;
        while (i + 2 * count + 1 < script.size() && script[i + 2 * count].code == kCompare && script[i + 2 * count + 1].code == kJumpIfEqual
               && script[i + 2 * count].component() == script[i].component()
               && script[i + 2 * count].number() == script[i].number() + static_cast<float>(count))
            ++count;
        if (count == cases)
            out.push_back({i, count});
        i += std::max<std::size_t>(2 * count, 1);
    }
    return out;
}

/// From `start` up to the end of what the script does there.
std::optional<Script> blockAt(const Script& script, std::size_t start)
{
    Script block;
    for (std::size_t i = start; i < script.size(); ++i) {
        if (script[i].isJump())
            return std::nullopt;
        block.push_back(script[i]);
        if (script[i].code == kEnd)
            return block;
    }
    return std::nullopt;
}

/// Takes a script with a case for each of `songs` to one with a case more. Nothing if the cases don't follow a rule that says what
/// the next one looks like.
class NextCase {
public:
    NextCase(const std::vector<std::size_t>& songs, std::size_t fresh) : m_songs(songs), m_fresh(fresh) {}

    std::optional<Script> extend(const Script& script) const
    {
        const std::size_t count = m_songs.size();
        Script out = script;
        const std::vector<Choice> choices = choicesOf(script, count);
        // Its cases, and then the new one behind everything else.
        std::vector<std::vector<Script>> blocks;
        std::set<std::size_t> known;
        for (const Choice& choice : choices) {
            std::vector<Script> cases;
            for (std::size_t k = 0; k < count; ++k) {
                const std::size_t start = script[choice.first + 2 * k + 1].target;
                auto block = blockAt(script, start);
                if (!block)
                    return std::nullopt;
                for (std::size_t i = 0; i < block->size(); ++i)
                    known.insert(start + i);
                cases.push_back(std::move(*block));
            }
            auto more = follow(cases);
            if (!more)
                return std::nullopt;
            blocks.push_back(std::move(*more));
        }
        for (std::size_t i = 0; i < script.size(); ++i) // songs have no other lines than those that are understood
            if (script[i].hasComponent() && std::ranges::contains(m_songs, script[i].component()) && !known.contains(i)
                && (script[i].code != kSend || script[i].words[1] != kStop))
                return std::nullopt;
        for (std::size_t c = 0; c < choices.size(); ++c)
            for (std::size_t k = 0; k < count; ++k)
                std::ranges::copy(blocks[c][k], out.begin() + static_cast<std::ptrdiff_t>(script[choices[c].first + 2 * k + 1].target));
        std::vector<std::size_t> starts;
        for (const auto& cases : blocks) {
            starts.push_back(out.size());
            out.append_range(cases.back());
        }
        // The lines that lead there, the last choice first: so the places of the others stay right.
        for (std::size_t c = choices.size(); c-- > 0;) {
            const std::size_t behind = choices[c].first + 2 * count;
            Step compare = script[behind - 2];
            compare.words.back() = std::bit_cast<std::uint32_t>(compare.number() + 1.0f);
            insert(out, behind, {compare, Step{.code = kJumpIfEqual, .words = {}, .target = starts[c]}});
            for (std::size_t& start : starts)
                start += 2; // (they all are behind it)
        }
        if (!stopFresh(out))
            return std::nullopt;
        return out;
    }

private:
    /// Puts steps in at `place`. Jumps go where they went.
    static void insert(Script& script, std::size_t place, const Script& steps)
    {
        for (Step& step : script)
            if (step.isJump() && step.target >= place)
                step.target += steps.size();
        Script moved = steps;
        for (Step& step : moved)
            if (step.isJump() && step.target >= place)
                step.target += steps.size();
        script.insert(script.begin() + static_cast<std::ptrdiff_t>(place), moved.begin(), moved.end());
    }

    /// What the cases are with one more, that included.
    std::optional<std::vector<Script>> follow(const std::vector<Script>& cases) const
    {
        const std::size_t count = cases.size();
        std::vector<Script> out = cases;
        out.push_back(cases.back());
        for (std::size_t i = 0; i < cases[0].size(); ++i) {
            for (const Script& one : cases)
                if (one.size() != cases[0].size() || one[i].code != cases[0][i].code || one[i].words.size() != cases[0][i].words.size())
                    return std::nullopt;
            const auto all = [&](const auto& rule) {
                for (std::size_t k = 0; k < count; ++k)
                    if (!rule(cases[k][i], k))
                        return false;
                return true;
            };
            if (all([&](const Step& step, std::size_t) { return step == cases[0][i]; }))
                continue;
            if (cases[0][i].code == kSend) { // the song itself
                if (!all([&](const Step& step, std::size_t k) { return step.component() == m_songs[k] && step.words[1] == cases[0][i].words[1]; }))
                    return std::nullopt;
                out[count][i].words[0] = static_cast<std::uint32_t>(m_fresh << 16);
                continue;
            }
            if (cases[0][i].code != kPush)
                return std::nullopt;
            const float first = cases[0][i].number();
            const auto put = [&](std::size_t k, float number) { out[k][i].words[0] = std::bit_cast<std::uint32_t>(number); };
            if (all([&](const Step& step, std::size_t k) { return step.number() == first + static_cast<float>(k); })) {
                put(count, first + static_cast<float>(count));
            } else if (all([&](const Step& step, std::size_t k) { return step.number() == static_cast<float>((k + 1) % count); })) { // the next one
                put(count - 1, static_cast<float>(count));
                put(count, 0.0f);
            } else {
                return std::nullopt;
            }
        }
        return out;
    }

    /// Where every song is told to stop, the new one is as well.
    bool stopFresh(Script& script) const
    {
        std::set<std::size_t> stopped;
        std::size_t last = 0;
        for (std::size_t i = 0; i < script.size(); ++i)
            if (script[i].code == kSend && script[i].words[1] == kStop && std::ranges::contains(m_songs, script[i].component())) {
                stopped.insert(script[i].component());
                last = i;
            }
        if (stopped.empty())
            return true;
        if (stopped.size() != m_songs.size())
            return false;
        insert(script, last + 1, {Step{.code = kSend, .words = {static_cast<std::uint32_t>(m_fresh << 16), kStop}, .target = 0}});
        return true;
    }

    const std::vector<std::size_t>& m_songs;
    std::size_t m_fresh;
};

// ---- The file --------------------------------------------------------------------------------------

/// Other bytes for parts of a file.
class Splices {
public:
    explicit Splices(ByteSpan file) : m_file(file) {}
    void put(std::size_t from, std::size_t to, ByteBuffer bytes) { m_parts[from] = {to, std::move(bytes)}; }
    void count(const AudioEntity::List& list, std::size_t count)
    {
        ByteBuffer bytes(2);
        storeScalar(bytes, 0, static_cast<std::uint16_t>(count));
        put(list.countAt, list.countAt + 2, std::move(bytes));
    }
    [[nodiscard]] ByteBuffer write(std::size_t end) const
    {
        ByteBuffer out;
        std::size_t at = 0;
        for (const auto& [from, part] : m_parts) {
            out.append_range(m_file.subspan(at, from - at));
            out.append_range(part.second);
            at = part.first;
        }
        out.append_range(m_file.subspan(at, end - at));
        return out;
    }

private:
    ByteSpan m_file;
    std::map<std::size_t, std::pair<std::size_t, ByteBuffer>> m_parts; ///< From -> to, and what is there now.
};

/// "InGameMusic22" -> "InGameMusic23"
std::string nextName(const std::string& name, std::size_t number)
{
    const std::size_t digits = name.size() - std::min(name.size(), name.find_last_not_of("0123456789") + 1);
    return std::format("{}{:0{}}", name.substr(0, name.size() - digits), number, std::max<std::size_t>(digits, 1));
}

} // namespace

std::optional<MusicList> MusicList::read(ByteSpan graph, std::string_view bank)
{
    const auto entity = parseAudioEntity(graph);
    const auto players = playersOf(graph);
    if (!entity || !players)
        return std::nullopt;
    std::map<std::size_t, std::string> songs; // component -> sound
    for (const SoundPlayer& player : *players)
        if (isBankName(player.bank, bank) && entity->components[player.component].type == kStereoOneShot)
            songs.emplace(player.component, player.sound);
    if (songs.size() < 3)
        return std::nullopt;

    // The script that starts them says which number each has.
    MusicList list;
    list.m_graph.assign(graph.begin(), graph.end());
    list.m_bank = bank;
    for (const AudioEntity::Component& component : entity->components) {
        if (component.type != kScript)
            continue;
        const auto script = readScript(graph, component.lists.front());
        if (!script)
            continue;
        for (const Choice& choice : choicesOf(*script, songs.size())) {
            std::vector<std::size_t> order;
            for (std::size_t k = 0; k < choice.cases; ++k)
                if (const auto block = blockAt(*script, (*script)[choice.first + 2 * k + 1].target))
                    for (const Step& step : *block)
                        if (step.code == kSend && step.words[1] == kStart && songs.contains(step.component()))
                            order.push_back(step.component());
            if (order.size() == songs.size() && std::set(order.begin(), order.end()).size() == songs.size())
                list.m_components = std::move(order);
        }
    }
    if (list.m_components.empty())
        return std::nullopt;
    for (const std::size_t component : list.m_components)
        list.m_songs.push_back(songs.at(component));
    return list;
}

Result<ByteBuffer> MusicList::withSong(std::string_view sound) const
{
    const auto unknown = [](std::string_view what) {
        return fail(ErrorCode::Unsupported, "the game's list of songs is made in a way that 26Viewer doesn't know ({}). A song can still take the place of another", what);
    };
    const auto entity = parseAudioEntity(m_graph);
    if (!entity)
        return std::unexpected(entity.error());
    const std::size_t count = m_components.size();
    const std::size_t fresh = entity->components.size();
    const auto songAt = [&](std::size_t component) { return static_cast<std::size_t>(std::ranges::find(m_components, component) - m_components.begin()); };
    const auto feedOf = [&](std::size_t link) { return songAt(loadScalar<std::uint16_t>(m_graph, link)); }; // count: no song

    Splices splices(m_graph);
    int mixers = 0, scripts = 0;
    for (std::size_t c = 0; c < entity->components.size(); ++c) {
        const AudioEntity::Component& component = entity->components[c];
        if (component.type == kScript) {
            const AudioEntity::List& words = component.lists.front();
            const auto script = readScript(m_graph, words);
            const auto longer = script ? NextCase(m_components, fresh).extend(*script) : std::nullopt;
            if (!longer) {
                // One that has nothing to do with songs may be anything.
                if (!script || std::ranges::any_of(*script, [&](const Step& step) { return step.hasComponent() && songAt(step.component()) < count; })
                    || !choicesOf(*script, count).empty())
                    return unknown(component.name);
                continue;
            }
            if (*longer == *script)
                continue;
            ByteBuffer bytes = writeScript(*longer);
            if (bytes.size() / 4 > 0xFFFF)
                return fail(ErrorCode::Unsupported, "the game's list of songs is full");
            splices.count(words, bytes.size() / 4);
            splices.put(words.first, words.end(), std::move(bytes));
            ++scripts;
            continue;
        }
        if (component.type == kSelector && component.lists.front().count == count) { // the draw: number, chance, 0, 1
            const AudioEntity::List& items = component.lists.front();
            const auto number = [&](std::size_t k) { return loadScalar<float>(m_graph, items.first + k * items.itemSize + 4); };
            bool isCounted = true;
            for (std::size_t k = 0; k < count; ++k)
                isCounted = isCounted && number(k) == static_cast<float>(k);
            if (!isCounted)
                continue;
            const ByteSpan last = ByteSpan(m_graph).subspan(items.end() - items.itemSize, items.itemSize);
            ByteBuffer item(last.begin(), last.end());
            storeScalar(item, 4, static_cast<float>(count));
            splices.count(items, count + 1);
            splices.put(items.end(), items.end(), std::move(item));
            continue;
        }
        // Whatever hears the songs: a mixer with a channel for each.
        std::size_t heard = 0;
        for (const std::size_t link : component.links)
            heard += feedOf(link) < count;
        if (heard == 0)
            continue;
        const auto channels = std::ranges::find_if(component.lists, [&](const AudioEntity::List& list) {
            return list.itemSize > 0 && std::ranges::any_of(component.links, [&](std::size_t link) { return link >= list.first && link < list.end() && feedOf(link) < count; });
        });
        if (heard != count || channels == component.lists.end())
            return unknown(component.name);
        const auto last = std::ranges::find_if(component.links, [&](std::size_t link) { return feedOf(link) == count - 1; });
        if (*last < channels->first || *last >= channels->end())
            return unknown(component.name);
        const std::size_t item = channels->first + (*last - channels->first) / channels->itemSize * channels->itemSize;
        const ByteSpan like = ByteSpan(m_graph).subspan(item, channels->itemSize);
        ByteBuffer channel(like.begin(), like.end());
        storeScalar(channel, *last - item, static_cast<std::uint16_t>(fresh));
        splices.count(*channels, channels->count + 1);
        splices.put(channels->end(), channels->end(), std::move(channel));
        ++mixers;
    }
    if (mixers == 0 || scripts == 0)
        return unknown("no mixer");

    // The component that plays it, like the last one: behind all others, so that their numbers stay.
    const AudioEntity::Component& last = entity->components[m_components.back()];
    ByteBuffer out = splices.write(entity->poolOffset);
    const std::size_t record = out.size();
    out.append_range(ByteSpan(m_graph).subspan(last.offset, last.size));
    const std::size_t pool = out.size();
    out.append_range(ByteSpan(m_graph).subspan(entity->poolOffset));
    storeScalar(out, 8, static_cast<std::uint32_t>(pool));
    storeScalar(out, 0x10, static_cast<std::uint32_t>(fresh + 1));
    std::size_t most = 0;
    for (const std::size_t component : m_components) {
        const std::string& name = entity->components[component].name;
        const std::size_t digits = name.find_last_not_of("0123456789") + 1;
        std::size_t number = 0;
        std::from_chars(name.data() + digits, name.data() + name.size(), number);
        most = std::max(most, number + 1);
    }
    return withNames(out, {{record + 4, nextName(last.name, most)}, {record + (last.soundNames.front() - last.offset), std::string(sound)}});
}

// ---- The plugin of Blur Map Builder ------------------------------------------------------------------

namespace {

constexpr std::string_view kTable = "local TRACKS =";

/// Where the table is: "{ … }".
std::optional<std::pair<std::size_t, std::size_t>> tableIn(std::string_view plugin)
{
    const std::size_t name = plugin.find(kTable);
    const std::size_t open = name == std::string_view::npos ? name : plugin.find_first_not_of(' ', name + kTable.size());
    if (open == std::string_view::npos || plugin[open] != '{')
        return std::nullopt;
    int depth = 0;
    for (std::size_t i = open; i < plugin.size(); ++i) {
        depth += plugin[i] == '{' ? 1 : plugin[i] == '}' ? -1 : 0;
        if (depth == 0)
            return std::pair(open, i + 1);
    }
    return std::nullopt;
}

} // namespace

std::optional<std::vector<MusicTrack>> readTracks(std::string_view plugin)
{
    const auto table = tableIn(plugin);
    if (!table)
        return std::nullopt;
    std::vector<MusicTrack> tracks;
    const std::string_view text = plugin.substr(table->first + 1, table->second - table->first - 2);
    for (std::size_t open = text.find('{'); open != std::string_view::npos; open = text.find('{', open + 1)) {
        const std::size_t close = text.find('}', open);
        if (close == std::string_view::npos)
            return std::nullopt;
        std::string_view line = text.substr(open + 1, close - open - 1);
        while (line.ends_with(' '))
            line.remove_suffix(1);
        const auto skip = [&line] {
            while (line.starts_with(' ') || line.starts_with(','))
                line.remove_prefix(1);
        };
        MusicTrack track;
        skip();
        const auto title = std::from_chars(line.data(), line.data() + line.size(), track.title);
        line.remove_prefix(static_cast<std::size_t>(title.ptr - line.data()));
        skip();
        const auto seconds = std::from_chars(line.data(), line.data() + line.size(), track.seconds);
        if (title.ec != std::errc() || seconds.ec != std::errc())
            return std::nullopt;
        track.more = line.substr(static_cast<std::size_t>(seconds.ptr - line.data()));
        tracks.push_back(std::move(track));
    }
    return tracks;
}

std::string withTracks(std::string_view plugin, std::span<const MusicTrack> tracks)
{
    const auto table = tableIn(plugin);
    if (!table)
        return std::string(plugin);
    std::string text = "{";
    for (const MusicTrack& track : tracks)
        text += std::format("{} {{ {}, {:.1f}{} }}", text.size() > 1 ? "," : "", track.title, track.seconds, track.more);
    text += text.size() > 1 ? " }" : "}";
    return std::string(plugin.substr(0, table->first)) + text + std::string(plugin.substr(table->second));
}

} // namespace viewer::games::blur
