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
#include <ranges>
#include <set>
#include <utility>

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
constexpr std::uint32_t kVariable = 0x14;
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

/// The cases that a script has for the songs, one for each: they can get one more, or lose the last one. Nothing comes back when they
/// don't follow a rule that says what another one looks like.
class SongCases {
public:
    explicit SongCases(const std::vector<std::size_t>& songs) : m_songs(songs) {}

    /// With one more, for the component `fresh`.
    [[nodiscard]] std::optional<Script> longer(const Script& script, std::size_t fresh) const
    {
        const std::size_t count = m_songs.size();
        Script out = script;
        const auto choices = read(script);
        if (!choices)
            return std::nullopt;
        std::vector<Script> added; // what the new one is, for each choice
        for (const Cases& one : *choices) {
            Script last = one.blocks.back();
            for (std::size_t i = 0; i < last.size(); ++i) {
                if (one.rules[i] == Rule::Song)
                    last[i].words[0] = componentWord(fresh);
                else if (one.rules[i] == Rule::Counted)
                    last[i].words[0] = numberWord(last[i].number() + 1.0f);
                else if (one.rules[i] == Rule::Next) // the one before it leads here now, and this one to the first
                    out[one.start(script, count - 1) + i].words[0] = numberWord(static_cast<float>(count));
            }
            added.push_back(std::move(last));
        }
        std::vector<std::size_t> starts; // behind everything else
        for (const Script& block : added) {
            starts.push_back(out.size());
            out.append_range(block);
        }
        // The lines that lead there, the last choice first: so the places of the others stay right.
        for (std::size_t c = choices->size(); c-- > 0;) {
            const std::size_t behind = (*choices)[c].choice.first + 2 * count;
            Step compare = script[behind - 2];
            compare.words.back() = numberWord(compare.number() + 1.0f);
            insert(out, behind, {compare, Step{.code = kJumpIfEqual, .words = {}, .target = starts[c]}});
            for (std::size_t& start : starts)
                start += 2; // (they all are behind it)
        }
        // Where every song is told to stop, the new one is as well.
        if (const auto stops = stopsIn(out); !stops.empty())
            insert(out, stops.back() + 1, {Step{.code = kSend, .words = {componentWord(fresh), kStop}, .target = 0}});
        return out;
    }

    /// With one fewer: `after` are the components that play the songs from now on, and `freed` is the one that plays none any more.
    [[nodiscard]] std::optional<Script> shorter(const Script& script, const std::vector<std::size_t>& after, std::size_t freed) const
    {
        const std::size_t count = m_songs.size();
        Script out = script;
        const auto choices = read(script);
        if (!choices)
            return std::nullopt;
        std::vector<bool> isGone(script.size());
        for (const Cases& one : *choices) {
            for (std::size_t k = 0; k + 1 < count; ++k)
                for (std::size_t i = 0; i < one.rules.size(); ++i) {
                    Step& step = out[one.start(script, k) + i];
                    if (one.rules[i] == Rule::Song)
                        step.words[0] = componentWord(after[k]);
                    else if (one.rules[i] == Rule::Next && k + 2 == count)
                        step.words[0] = numberWord(0.0f); // it is the last one now, and leads to the first
                }
            const std::size_t line = one.choice.first + 2 * (count - 1);
            isGone[line] = isGone[line + 1] = true;
        }
        for (const Cases& one : *choices) { // what the last case did, unless something else goes there
            const std::size_t start = one.start(script, count - 1), end = start + one.rules.size();
            const bool isUsed = (start > 0 && script[start - 1].code != kEnd && !isGone[start - 1])
                                || std::ranges::any_of(std::views::iota(std::size_t{0}, script.size()), [&](std::size_t i) {
                                       return script[i].isJump() && !isGone[i] && script[i].target >= start && script[i].target < end;
                                   });
            for (std::size_t i = start; i < end && !isUsed; ++i)
                isGone[i] = true;
        }
        for (const std::size_t stop : stopsIn(script))
            if (script[stop].component() == freed)
                isGone[stop] = true;

        std::vector<std::size_t> now; // where each step is afterwards; one that is gone: where the next one is
        Script kept;
        for (std::size_t i = 0; i < script.size(); ++i) {
            now.push_back(kept.size());
            if (isGone[i])
                continue;
            if (out[i].hasComponent() && out[i].component() == freed)
                return std::nullopt; // something else is done with it
            kept.push_back(std::move(out[i]));
        }
        for (Step& step : kept)
            if (step.isJump())
                step.target = now[step.target];
        return kept;
    }

private:
    /// How a step differs from case to case.
    enum class Rule {
        Same,
        Song,    ///< It is sent to the song's own component.
        Counted, ///< A number that is one more in every case.
        Next,    ///< The number of the next song; behind the last one comes the first.
    };
    /// A choice between the songs, with what happens in each case.
    struct Cases {
        Choice choice;
        std::vector<Script> blocks;
        std::vector<Rule> rules; ///< One for each step of a block.

        [[nodiscard]] std::size_t start(const Script& script, std::size_t k) const { return script[choice.first + 2 * k + 1].target; }
    };

    static std::uint32_t componentWord(std::size_t component) { return static_cast<std::uint32_t>(component << 16); }
    static std::uint32_t numberWord(float number) { return std::bit_cast<std::uint32_t>(number); }

    /// The choices between the songs. Nothing if one doesn't follow the rules, or if something else is done with a song than to stop it.
    [[nodiscard]] std::optional<std::vector<Cases>> read(const Script& script) const
    {
        std::vector<Cases> out;
        std::set<std::size_t> known;
        for (const Choice& choice : choicesOf(script, m_songs.size())) {
            Cases one{choice, {}, {}};
            for (std::size_t k = 0; k < choice.cases; ++k) {
                const std::size_t start = one.start(script, k);
                auto block = blockAt(script, start);
                if (!block)
                    return std::nullopt;
                for (std::size_t i = 0; i < block->size(); ++i)
                    known.insert(start + i);
                one.blocks.push_back(std::move(*block));
            }
            auto rules = rulesOf(one.blocks);
            if (!rules)
                return std::nullopt;
            one.rules = std::move(*rules);
            out.push_back(std::move(one));
        }
        for (std::size_t i = 0; i < script.size(); ++i)
            if (script[i].hasComponent() && std::ranges::contains(m_songs, script[i].component()) && !known.contains(i)
                && (script[i].code != kSend || script[i].words[1] != kStop))
                return std::nullopt;
        std::set<std::size_t> stopped;
        for (const std::size_t stop : stopsIn(script))
            stopped.insert(script[stop].component());
        if (!stopped.empty() && stopped.size() != m_songs.size())
            return std::nullopt;
        return out;
    }

    [[nodiscard]] std::optional<std::vector<Rule>> rulesOf(const std::vector<Script>& blocks) const
    {
        std::vector<Rule> rules;
        for (std::size_t i = 0; i < blocks[0].size(); ++i) {
            const Step& first = blocks[0][i];
            for (const Script& one : blocks)
                if (one.size() != blocks[0].size() || one[i].code != first.code || one[i].words.size() != first.words.size())
                    return std::nullopt;
            const auto all = [&](const auto& rule) {
                for (std::size_t k = 0; k < blocks.size(); ++k)
                    if (!rule(blocks[k][i], k))
                        return false;
                return true;
            };
            if (all([&](const Step& step, std::size_t) { return step == first; }))
                rules.push_back(Rule::Same);
            else if (first.code == kSend && all([&](const Step& step, std::size_t k) { return step.component() == m_songs[k] && step.words[1] == first.words[1]; }))
                rules.push_back(Rule::Song);
            else if (first.code == kPush && all([&](const Step& step, std::size_t k) { return step.number() == first.number() + static_cast<float>(k); }))
                rules.push_back(Rule::Counted);
            else if (first.code == kPush && all([&](const Step& step, std::size_t k) { return step.number() == static_cast<float>((k + 1) % blocks.size()); }))
                rules.push_back(Rule::Next);
            else
                return std::nullopt;
        }
        return rules;
    }

    /// The steps that tell a song to stop.
    [[nodiscard]] std::vector<std::size_t> stopsIn(const Script& script) const
    {
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < script.size(); ++i)
            if (script[i].code == kSend && script[i].words[1] == kStop && std::ranges::contains(m_songs, script[i].component()))
                out.push_back(i);
        return out;
    }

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

    const std::vector<std::size_t>& m_songs;
};

// ---- The file --------------------------------------------------------------------------------------

/// Other bytes for parts of a file.
class Splices {
public:
    explicit Splices(ByteSpan file) : m_file(file) {}
    /// Two at the same place come in the order in which they are put.
    void put(std::size_t from, std::size_t to, ByteBuffer bytes) { m_parts.emplace(from, std::pair(to, std::move(bytes))); }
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
    std::multimap<std::size_t, std::pair<std::size_t, ByteBuffer>> m_parts; ///< From -> to, and what is there now.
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
    if (songs.size() < kFewest)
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

namespace {

std::unexpected<Error> unknownList(std::string_view what)
{
    return fail(ErrorCode::Unsupported, "the game's list of songs is made in a way that 26Viewer doesn't know ({})", what);
}

/// Everything in a graph that has a place for each of its songs, by where it is.
struct Places {
    /// A script with something for the songs in it.
    struct Scripted {
        AudioEntity::List words;
        Script script;
    };
    /// Something that hears the songs, with a channel for each.
    struct Mixer {
        AudioEntity::List channels;
        std::vector<std::size_t> links; ///< Where each song's channel says whom it hears, in the order of the songs.

        [[nodiscard]] std::size_t channelOf(std::size_t song) const
        {
            return channels.first + (links[song] - channels.first) / channels.itemSize * channels.itemSize;
        }
    };
    std::vector<Scripted> scripts;
    std::vector<Mixer> mixers;
    std::vector<AudioEntity::List> draws; ///< An item for each song: its number, its chance, 0, 1.

    static Result<Places> of(ByteSpan graph, const AudioEntity& entity, const std::vector<std::size_t>& songs)
    {
        Places places;
        const std::size_t count = songs.size();
        const auto isSong = [&](std::size_t component) { return std::ranges::contains(songs, component); };
        for (std::size_t c = 0; c < entity.components.size(); ++c) {
            const AudioEntity::Component& component = entity.components[c];
            for (const std::size_t use : component.uses)
                if (isSong(loadScalar<std::uint32_t>(graph, use)))
                    return unknownList(component.name);
            if (component.type == kScript) {
                const AudioEntity::List& words = component.lists.front();
                auto script = readScript(graph, words);
                if (!script)
                    return unknownList(component.name);
                if (!choicesOf(*script, count).empty() || std::ranges::any_of(*script, [&](const Step& step) { return step.hasComponent() && isSong(step.component()); }))
                    places.scripts.push_back({words, std::move(*script)});
                continue;
            }
            if (component.type == kSelector && component.lists.front().count == count) {
                const AudioEntity::List& items = component.lists.front();
                bool isCounted = true;
                for (std::size_t k = 0; k < count; ++k)
                    isCounted = isCounted && loadScalar<float>(graph, items.first + k * items.itemSize + kNumberInDraw) == static_cast<float>(k);
                if (isCounted)
                    places.draws.push_back(items);
                continue;
            }
            Mixer mixer;
            mixer.links.resize(count);
            std::size_t heard = 0;
            for (const std::size_t link : component.links) {
                const auto song = std::ranges::find(songs, std::size_t{loadScalar<std::uint16_t>(graph, link)});
                if (song == songs.end())
                    continue;
                const auto list = std::ranges::find_if(component.lists, [&](const AudioEntity::List& one) { return link >= one.first && link < one.end(); });
                if (list == component.lists.end() || (heard > 0 && list->first != mixer.channels.first))
                    return unknownList(component.name);
                mixer.channels = *list;
                mixer.links[static_cast<std::size_t>(song - songs.begin())] = link;
                ++heard;
            }
            if (heard == 0)
                continue;
            if (heard != count || std::ranges::contains(mixer.links, std::size_t{0}))
                return unknownList(component.name);
            places.mixers.push_back(std::move(mixer));
        }
        if (places.mixers.empty() || places.scripts.empty())
            return unknownList("no mixer");
        return places;
    }

    static constexpr std::size_t kNumberInDraw = 4; ///< Where an item of a draw has its number.
};

/// "InGameMusic22" -> "InGameMusic"
std::string_view wordIn(std::string_view name) { return name.substr(0, name.find_last_not_of("0123456789") + 1); }

/// "InGameMusic22" -> 22
std::size_t numberIn(std::string_view name)
{
    const std::string_view digits = name.substr(wordIn(name).size());
    std::size_t number = 0;
    std::from_chars(digits.data(), digits.data() + digits.size(), number);
    return number;
}

/// Whether something with this name is what a song has left behind: it is called like the other songs, with a number.
bool isLeft(std::string_view name, std::string_view song) { return wordIn(name) == wordIn(song) && wordIn(name).size() < name.size(); }

/// Whether something in the graph has to do with this component.
bool isUsed(ByteSpan graph, const AudioEntity& entity, std::size_t number)
{
    return std::ranges::any_of(entity.components, [&](const AudioEntity::Component& one) {
        if (std::ranges::any_of(one.links, [&](std::size_t link) { return loadScalar<std::uint16_t>(graph, link) == number; })
            || std::ranges::any_of(one.uses, [&](std::size_t use) { return loadScalar<std::uint32_t>(graph, use) == number; }))
            return true;
        if (one.type != kScript)
            return false;
        const auto script = readScript(graph, one.lists.front());
        return !script || std::ranges::any_of(*script, [&](const Step& step) { return step.hasComponent() && step.component() == number; });
    });
}

/// What is left of a song that isn't the last component of its graph: something that does nothing, so that the others keep their
/// numbers. The game's own graphs have such ones, too. The next song that is put in takes its place.
ByteBuffer nothing(std::uint32_t name)
{
    ByteBuffer record(12);
    storeScalar(record, 0, kVariable);
    storeScalar(record, 4, name);
    storeScalar(record, 8, 0.0f);
    return record;
}

ByteBuffer slice(ByteSpan data, std::size_t from, std::size_t size)
{
    const ByteSpan part = data.subspan(from, size);
    return {part.begin(), part.end()};
}

/// The file with these changes, and with its header as it has to be.
ByteBuffer assembled(ByteSpan graph, const AudioEntity& entity, const Splices& splices, ByteSpan added, std::size_t components)
{
    ByteBuffer out = splices.write(entity.poolOffset);
    out.append_range(added);
    const std::size_t pool = out.size();
    out.append_range(graph.subspan(entity.poolOffset));
    storeScalar(out, 8, static_cast<std::uint32_t>(pool));
    storeScalar(out, 0x10, static_cast<std::uint32_t>(components));
    return out;
}

} // namespace

Result<ByteBuffer> MusicList::withSong(std::string_view sound) const
{
    const auto entity = parseAudioEntity(m_graph);
    if (!entity)
        return std::unexpected(entity.error());
    const auto places = Places::of(m_graph, *entity, m_components);
    if (!places)
        return std::unexpected(places.error());
    const std::size_t count = m_components.size();
    const AudioEntity::Component& last = entity->components[m_components.back()];

    // Behind all others, so that their numbers stay, or where a song has left its place.
    std::size_t number = 0;
    for (const std::size_t component : m_components)
        number = std::max(number, numberIn(entity->components[component].name) + 1);
    const std::string name = nextName(last.name, number);
    auto left = std::ranges::find_if(entity->components, [&](const AudioEntity::Component& one) { return one.type == kVariable && one.name == name; });
    if (left != entity->components.end() && isUsed(m_graph, *entity, static_cast<std::size_t>(left - entity->components.begin())))
        left = entity->components.end();
    const auto fresh = static_cast<std::size_t>(left - entity->components.begin());

    Splices splices(m_graph);
    const SongCases cases(m_components);
    for (const Places::Scripted& one : places->scripts) {
        const auto longer = cases.longer(one.script, fresh);
        if (!longer)
            return unknownList("a script");
        ByteBuffer bytes = writeScript(*longer);
        if (bytes.size() / 4 > 0xFFFF)
            return fail(ErrorCode::Unsupported, "the game's list of songs is full");
        splices.count(one.words, bytes.size() / 4);
        splices.put(one.words.first, one.words.end(), std::move(bytes));
    }
    for (const AudioEntity::List& items : places->draws) {
        ByteBuffer item = slice(m_graph, items.end() - items.itemSize, items.itemSize);
        storeScalar(item, Places::kNumberInDraw, static_cast<float>(count));
        splices.count(items, count + 1);
        splices.put(items.end(), items.end(), std::move(item));
    }
    for (const Places::Mixer& mixer : places->mixers) {
        const std::size_t like = mixer.channelOf(count - 1);
        ByteBuffer channel = slice(m_graph, like, mixer.channels.itemSize);
        storeScalar(channel, mixer.links.back() - like, static_cast<std::uint16_t>(fresh));
        splices.count(mixer.channels, mixer.channels.count + 1);
        splices.put(mixer.channels.end(), mixer.channels.end(), std::move(channel));
    }
    ByteBuffer record = slice(m_graph, last.offset, last.size); // like the last one
    const bool isBehind = left == entity->components.end();
    if (!isBehind)
        splices.put(left->offset, left->offset + left->size, std::exchange(record, {}));
    const ByteBuffer out = assembled(m_graph, *entity, splices, record, entity->components.size() + isBehind);
    const auto now = parseAudioEntity(out);
    if (!now)
        return std::unexpected(now.error());
    const AudioEntity::Component& song = now->components[fresh];
    return withNames(out, {{song.offset + 4, name}, {song.soundNames.front(), std::string(sound)}});
}

Result<ByteBuffer> MusicList::withoutSong(std::size_t place) const
{
    const std::size_t count = m_components.size();
    if (place >= count)
        return fail(ErrorCode::NotFound, "there is no song {} in the game's list", place + 1);
    if (count <= kFewest)
        return fail(ErrorCode::Unsupported, "the game's list has to keep at least {} songs, so {} stays", kFewest, m_songs[place]);
    const auto entity = parseAudioEntity(m_graph);
    if (!entity)
        return std::unexpected(entity.error());
    const auto places = Places::of(m_graph, *entity, m_components);
    if (!places)
        return std::unexpected(places.error());

    // The component with the highest number goes: so no other one gets another number. If that isn't the one of this song, the song in it
    // moves over, with all that belongs to it.
    const std::size_t freed = std::ranges::max(m_components), hole = m_components[place];
    const auto songAt = [&](std::size_t component) { return static_cast<std::size_t>(std::ranges::find(m_components, component) - m_components.begin()); };
    std::vector<std::size_t> after = m_components;
    std::ranges::replace(after, freed, hole);
    after.erase(after.begin() + static_cast<std::ptrdiff_t>(place));

    ByteBuffer graph = m_graph;
    const auto move = [&](std::size_t from, std::size_t to, std::size_t size) {
        std::ranges::copy(ByteSpan(m_graph).subspan(from, size), graph.begin() + static_cast<std::ptrdiff_t>(to));
    };
    const AudioEntity::Component &mover = entity->components[freed], &gone = entity->components[hole];
    constexpr std::size_t kName = 8; // the type and the name in front of a component: these stay where they are
    if (mover.size != gone.size || mover.type != gone.type)
        return unknownList(gone.name);
    move(mover.offset + kName, gone.offset + kName, mover.size - kName);
    for (const Places::Mixer& mixer : places->mixers) {
        const std::size_t from = mixer.channelOf(songAt(freed)), to = mixer.channelOf(place);
        if (mixer.links[songAt(freed)] - from != mixer.links[place] - to)
            return unknownList("a mixer");
        move(from, to, mixer.channels.itemSize);
        storeScalar(graph, mixer.links[place], static_cast<std::uint16_t>(hole));
    }
    for (const AudioEntity::List& items : places->draws)
        for (std::size_t k = place; k + 1 < count; ++k) {
            const std::size_t to = items.first + k * items.itemSize;
            move(to + items.itemSize, to, items.itemSize);
            storeScalar(graph, to + Places::kNumberInDraw, static_cast<float>(k));
        }

    Splices splices(graph);
    const SongCases cases(m_components);
    for (const Places::Scripted& one : places->scripts) {
        const auto shorter = cases.shorter(one.script, after, freed);
        if (!shorter)
            return unknownList("a script");
        ByteBuffer bytes = writeScript(*shorter);
        splices.count(one.words, bytes.size() / 4);
        splices.put(one.words.first, one.words.end(), std::move(bytes));
    }
    for (const AudioEntity::List& items : places->draws) {
        splices.count(items, count - 1);
        splices.put(items.end() - items.itemSize, items.end(), {});
    }
    for (const Places::Mixer& mixer : places->mixers) {
        const std::size_t channel = mixer.channelOf(songAt(freed));
        splices.count(mixer.channels, mixer.channels.count - 1);
        splices.put(channel, channel + mixer.channels.itemSize, {});
    }
    std::size_t components = entity->components.size();
    const bool isLast = freed + 1 == components;
    splices.put(mover.offset, mover.offset + mover.size, isLast ? ByteBuffer() : nothing(loadScalar<std::uint32_t>(m_graph, mover.offset + 4)));
    // What earlier songs have left behind goes along, when it is at the end now.
    if (isLast)
        for (--components; components > 0; --components) {
            const AudioEntity::Component& left = entity->components[components - 1];
            if (left.type != kVariable || !isLeft(left.name, mover.name) || isUsed(m_graph, *entity, components - 1))
                break;
            splices.put(left.offset, left.offset + left.size, {});
        }
    return withoutUnusedNames(assembled(graph, *entity, splices, {}, components));
}

} // namespace viewer::games::blur
