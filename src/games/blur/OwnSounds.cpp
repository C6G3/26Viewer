// How a car gets sounds of its own, after csharp/src/Bmb.Core/OwnSound.cs of Blur Map Builder (https://github.com/MdPro64/blur-map-builder).
//
//   AmaxVehicle.vehicleAudioEntity -> AudioEntityProxy -> AudioEntityDef (which sounds, and what they depend on)
//     -> AudioObject.filename "GTR_engine.dat" (a graph: what is played when, and how fast) -> a bank, "GTR.baf"
//
// What changes is in the bank, so all that names it is copied: the graphs, their objects, the entity, and the proxy. The game also has a list
// of the banks that each graph needs (audio/datbanklists.wbl).

#include "OwnSounds.hpp"

#include "BafBank.hpp"
#include "CarSound.hpp"

#include "viewer/core/ByteSource.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <optional>

namespace viewer::games::blur {

namespace {

constexpr std::size_t kPiece = 64; ///< A bank holds sounds in pieces of so many samples.
constexpr double kLoudest = 0.98;

struct Kind {
    std::string_view name;
    bool isLoop;
    /// Sounds in the banks. "#" is a number, and "*" at the start anything.
    std::vector<std::string_view> sounds;
};

const std::vector<Kind>& kinds()
{
    static const std::vector<Kind> kKinds{
        {"engine", true, {"*_engine_#", "*_eng_#", "*_exhaust_#", "*_ext_#", "*_exta_#", "*_induction_#", "*_ind_#", "*_engine_decel", "*_eng_decel", "*_exhaust_decel",
                          "*_ext_decel", "*_exta_decel", "*_induction_decel", "*_ind_decel"}},
        {"supercharger", true, {"*_sc_#"}},
        {"turbo_spool", true, {"*_turbo_spool", "*_induction_boost"}},
        {"turbo_bov", false, {"*_turbo_bov", "*_turbo_bov#"}},
        {"turbo_air", true, {"*_turbo_air", "*_ext_air"}},
        {"gear", false, {"transmission_race_gear_up", "transmission_race_gear_down"}},
        {"gear_whine", true, {"transmission_straight", "transmission_helix"}},
        {"gear_crunch", false, {"gears_crunch_#", "grinding_loop_#"}},
        {"pops", false, {"pop_#", "bang_both", "bang_left", "bang_right"}},
        {"damage", true, {"steam_loop", "car_fire", "car_fire#", "car_fire#l", "car_firel"}},
        {"tyre_roll", true, {"asphalt_road", "concrete_road", "cobbles_road", "wood_road", "metal_road"}},
        {"tyre_skid", true, {"asphalt_lateral_#"}},
        {"tyre_brake", true, {"asphalt_brakes", "asphalt_brakes_abs"}},
        {"tyre_spin", true, {"asphalt_spin"}},
    };
    return kKinds;
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

/// "GTR_Engine_2695" -> "gtr_engine_#".
std::string shapeOf(std::string_view name)
{
    std::string out;
    for (const char c : toLower(name))
        if (!isDigit(c))
            out += c;
        else if (out.empty() || out.back() != '#')
            out += '#';
    return out;
}

/// The last number in a name, or 0.
double numberIn(std::string_view name)
{
    std::size_t end = name.size();
    while (end && !isDigit(name[end - 1]))
        --end;
    std::size_t start = end;
    while (start && isDigit(name[start - 1]))
        --start;
    int number = 0;
    std::from_chars(name.data() + start, name.data() + end, number);
    return number;
}

const Kind* kindOf(std::string_view sound)
{
    const std::string shape = shapeOf(sound);
    for (const Kind& kind : kinds())
        for (const std::string_view wanted : kind.sounds)
            if (wanted.starts_with('*') ? shape.ends_with(wanted.substr(1)) : shape == wanted)
                return &kind;
    return nullptr;
}

/// All channels together, from -1 to 1.
std::vector<float> mono(const AudioClip& clip)
{
    std::vector<float> out(clip.frames());
    for (std::size_t i = 0; i < out.size() * clip.channels; ++i)
        out[i / clip.channels] += static_cast<float>(clip.samples[i]) / 32768.0f / static_cast<float>(clip.channels);
    return out;
}

double loudness(std::span<const float> sound)
{
    double sum = 0;
    for (const float value : sound)
        sum += double{value} * value;
    return std::sqrt(sum / static_cast<double>(std::max<std::size_t>(sound.size(), 1)));
}

/// `count` samples of a sound that starts again at its end, read `speed` times as fast.
std::vector<float> readAt(std::span<const float> sound, double speed, std::size_t count)
{
    // How much there is up to each place: the mean between two places is what a slower ear hears of it.
    std::vector<double> until(sound.size() + 1);
    for (std::size_t i = 0; i < sound.size(); ++i)
        until[i + 1] = until[i] + sound[i];
    const auto length = static_cast<double>(sound.size());
    const auto sumTo = [&](double place) {
        const double rounds = std::floor(place / length), inside = place - rounds * length;
        const auto at = std::min(static_cast<std::size_t>(inside), sound.size() - 1);
        return rounds * until.back() + std::lerp(until[at], until[at + 1], inside - static_cast<double>(at));
    };
    std::vector<float> out(count);
    const double width = std::max(speed, 1.0);
    for (std::size_t i = 0; i < count; ++i) {
        const double place = static_cast<double>(i) * speed;
        out[i] = static_cast<float>((sumTo(place + width) - sumTo(place)) / width);
    }
    return out;
}

AudioClip clipOf(std::span<const float> sound, double volume, const AudioClip& like)
{
    AudioClip out;
    out.sampleRate = like.sampleRate;
    out.channels = like.channels;
    out.samples.reserve(sound.size() * like.channels);
    for (const float value : sound)
        out.samples.insert(out.samples.end(), like.channels, static_cast<std::int16_t>(std::lround(std::clamp(value * volume, -kLoudest, kLoudest) * 32767)));
    return out;
}

class Maker {
public:
    Maker(const GameFiles& game, const json::Value& car, const Recordings& recordings, const std::string& key)
        : m_game(game), m_car(car), m_recordings(recordings), m_key(key), m_taken(game.recordIds())
    {
    }

    Result<OwnSounds> make()
    {
        auto list = m_game.read("audio/datbanklists.wbl");
        if (!list)
            return std::unexpected(list.error());
        readList({reinterpret_cast<const char*>(list->data()), list->size()});
        // The game has another sound for the cars of the others, and in a network even for one's own.
        for (const auto& [field, alike] : std::initializer_list<std::pair<const char*, std::vector<const char*>>>{
                 {"vehicleAudioEntity", {}},
                 {"aiVehicleAudioEntity", {"aiVehicleAudioEntity_PS3", "aiBossBattleVehicleAudioEntity_PS3"}},
                 {"dryWheelAudioEntity", {}},
                 {"aiDryWheelAudioEntity", {}}}) {
            const auto link = copyOf(field);
            if (!link)
                return std::unexpected(link.error());
            if (link->empty())
                continue;
            m_out.fields.set(field, *link);
            for (const char* other : alike)
                m_out.fields.set(other, *link);
        }
        if (m_out.used.empty())
            return m_out;
        if (auto done = writeTables(); !done)
            return std::unexpected(done.error());
        const ByteSpan lines = asBytes(m_newLines);
        m_out.files.emplace_back(std::format("audio/{}.wbl", m_key), ByteBuffer(lines.begin(), lines.end()));
        for (auto& [path, data] : m_banks)
            m_out.files.emplace_back(path, std::move(data));
        for (auto& [path, data] : m_graphs)
            m_out.files.emplace_back(path, std::move(data));
        return m_out;
    }

private:
    /// "X.dat,X.baf,Car_Common.baf,;"
    void readList(std::string_view text)
    {
        std::vector<std::string> words;
        std::string word;
        const auto endWord = [&] {
            if (!word.empty() && word != "nil")
                words.push_back(word);
            word.clear();
        };
        for (const char c : text) {
            if (c == ',' || c == ';')
                endWord();
            else if (c > ' ')
                word += c;
            if (c == ';' && !words.empty()) {
                const std::string name = toLower(words.front());
                words.erase(words.begin());
                m_banksOf.insert_or_assign(name, std::move(words));
                words.clear();
            }
        }
    }

    std::uint32_t newId(const std::string& what)
    {
        const std::uint32_t id = newRecordId(m_key + " sound " + what, m_taken);
        m_taken.insert(id);
        m_out.records.insert(id);
        return id;
    }

    static void collect(const json::Value& value, std::vector<std::uint32_t>& ids)
    {
        if (const auto id = flaskLinked(value); id && !std::ranges::contains(ids, *id))
            ids.push_back(*id);
        for (const json::Value& item : value.asArray())
            collect(item, ids);
        for (const auto& [name, member] : value.asObject())
            collect(member, ids);
    }

    /// A copy of what a field of the car refers to, if something in it changes. Returns the link to it.
    Result<std::string> copyOf(const char* field)
    {
        const GameFiles::Record* proxy = m_game.linked(m_car[field]);
        auto sound = proxy ? m_game.values(*proxy) : Result<json::Value>(json::Value());
        const GameFiles::Record* wiring = sound ? m_game.linked((*sound)["EntityDef"]) : nullptr;
        if (!wiring)
            return std::string();
        const auto parts = m_game.values(*wiring);
        if (!parts)
            return std::unexpected(parts.error());
        std::vector<std::uint32_t> ids;
        collect(*parts, ids);
        bool isChanged = false;
        for (const std::uint32_t id : ids) {
            const GameFiles::Record* object = m_game.find(id);
            if (!object || object->type != "AudioObject" || m_objects.contains(id))
                continue;
            const auto values = m_game.values(*object);
            const std::string file = values ? (*values)["filename"].asString() : "";
            bool namesCopy = false;
            for (const std::string& bank : m_banksOf[toLower(file)]) {
                const auto copied = copyBank(bank);
                if (!copied)
                    return std::unexpected(copied.error());
                namesCopy = namesCopy || *copied;
            }
            if (!namesCopy)
                continue;
            if (auto done = copyGraph(file); !done)
                return std::unexpected(done.error());
            const std::uint32_t copy = newId(file);
            m_objects.emplace(id, copy);
            json::Value own = *values;
            own.set("filename", m_names.ofFile(file));
            m_records.push_back({copy, object->type, std::move(own)});
            isChanged = true;
        }
        if (!isChanged)
            return std::string();
        m_wirings.emplace(wiring->id, newId(wiring->name));
        sound->set("EntityDef", flaskLink(m_wirings.at(wiring->id)));
        const std::uint32_t copy = newId(std::string(field));
        m_records.push_back({copy, proxy->type, std::move(*sound)});
        return flaskLink(copy);
    }

    /// "Dodge_V10_AI.baf" -> "Dodge_V10".
    static std::string stemOf(std::string_view file) { return std::string(file.substr(0, file.rfind('.'))); }
    static std::string commonOf(std::string_view file)
    {
        const std::string stem = stemOf(file);
        return stem.ends_with("_AI") ? stem.substr(0, stem.size() - 3) : stem;
    }

    /// Copies a bank if one of its sounds changes. Returns whether there is a copy.
    Result<bool> copyBank(const std::string& file)
    {
        if (const auto known = m_isCopied.find(toLower(file)); known != m_isCopied.end())
            return known->second;
        m_isCopied[toLower(file)] = false;
        auto data = m_game.read("audio/" + file);
        if (!data)
            return false; // (one of the game's names a bank that isn't there)
        const BafFormat format;
        const auto bank = format.open(memorySource(*data));
        if (!bank)
            return std::unexpected(bank.error());
        std::vector<std::optional<AudioClip>> replaced((*bank)->sounds().size());
        bool isChanged = false;
        for (std::size_t i = 0; i < replaced.size(); ++i) {
            const SoundInfo& sound = (*bank)->sounds()[i];
            const Kind* kind = kindOf(sound.name);
            const auto recording = kind ? m_recordings.clips.find(std::string(kind->name)) : m_recordings.clips.end();
            if (recording == m_recordings.clips.end())
                continue;
            const auto original = (*bank)->decode(i);
            if (!original || original->frames() < kPiece || recording->second.frames() < kPiece)
                continue;
            replaced[i] = inPlaceOf(*original, *kind, recording->second, speedOf(sound.name, *kind, (*bank)->sounds()));
            m_out.used.insert(std::string(kind->name));
            isChanged = true;
        }
        if (!isChanged)
            return false;
        auto made = format.rebuild(*data, replaced);
        if (!made)
            return std::unexpected(made.error());
        const std::string stem = stemOf(file);
        m_names.add(stem, commonOf(file));
        m_commons.insert(toLower(commonOf(file)));
        m_names.putIntoBank(*made);
        m_banks.emplace_back(std::format("audio/{}.baf", m_names.of(stem)), std::move(*made));
        m_isCopied[toLower(file)] = true;
        return true;
    }

    /// How much faster than recorded a sound is read.
    double speedOf(std::string_view name, const Kind& kind, std::span<const SoundInfo> all) const
    {
        const bool isEngine = kind.name == "engine";
        if (!isEngine && kind.name != "supercharger")
            return 1;
        std::set<double> steps;
        for (const SoundInfo& sound : all)
            if (kindOf(sound.name) == &kind && !toLower(sound.name).ends_with("decel"))
                steps.insert(numberIn(sound.name));
        if (steps.empty())
            return 1;
        const double middle = *std::next(steps.begin(), static_cast<std::ptrdiff_t>(steps.size() / 2)); // of a supercharger
        if (!isEngine)
            return numberIn(name) / std::max(middle, 1.0);
        const double low = *std::next(steps.begin(), steps.size() > 1 ? 1 : 0);
        const double revs = toLower(name).ends_with("decel") ? 0.9 * low : numberIn(name); // (that one is for a foot off the gas)
        return revs / std::max(m_recordings.revs, 1.0);
    }

    static AudioClip inPlaceOf(const AudioClip& original, const Kind& kind, const AudioClip& recording, double speed)
    {
        const double rates = static_cast<double>(recording.sampleRate) / std::max(original.sampleRate, 1u);
        const std::vector<float> before = mono(original);
        std::vector<float> now;
        if (kind.isLoop) {
            now = loopOf(recording, speed * rates, before.size());
        } else { // as long as the recording is
            now = readAt(mono(recording), rates, std::max(static_cast<std::size_t>(static_cast<double>(recording.frames()) / rates) / kPiece, std::size_t{1}) * kPiece);
            const std::size_t fading = std::min<std::size_t>(now.size() / 8, 480);
            for (std::size_t i = 0; i < fading; ++i)
                now[now.size() - 1 - i] *= static_cast<float>(i) / static_cast<float>(fading);
        }
        return clipOf(now, loudness(before) / std::max(loudness(now), 1e-6), original);
    }

    Result<void> copyGraph(const std::string& file)
    {
        auto data = m_game.read("audio/dat/" + file);
        if (!data)
            return std::unexpected(data.error());
        const std::string stem = stemOf(file);
        const auto common = std::ranges::find_if(m_commons, [small = toLower(stem)](const std::string& start) { return small.starts_with(start); });
        m_names.add(stem, common != m_commons.end() ? *common : "");
        m_names.putIntoGraph(*data);
        m_graphs.emplace_back(std::format("audio/dat/{}.dat", m_names.of(stem)), std::move(*data));
        m_newLines += m_names.ofFile(file) + ",";
        for (const std::string& bank : m_banksOf[toLower(file)])
            m_newLines += m_names.ofFile(bank) + ",";
        m_newLines += ";\r\n";
        return {};
    }

    Result<void> writeTables()
    {
        const auto like = m_game.tableWith("AudioObject");
        auto records = like ? makeFlask(*like, m_records) : Result<ByteBuffer>(std::unexpected(like.error()));
        if (!records)
            return std::unexpected(records.error());
        m_out.files.emplace_back(m_key + " sound.bin", std::move(*records));

        FlaskNames names;
        names.records = m_objects;
        for (const auto& [before, now] : m_wirings) {
            names.records.emplace(before, now);
            names.only.insert(before);
        }
        names.change = [this](const std::string& field, const std::string& text) {
            if (field != "name" && field != "Name")
                return text;
            for (const auto& [before, now] : m_wirings)
                if (const GameFiles::Record* wiring = m_game.find(before); wiring && wiring->name == text)
                    return std::format("{} {:x}", m_key, now);
            return text;
        };
        const auto from = m_game.tableWith("AudioEntityDef");
        auto wirings = from ? renamedFlask(*from, names) : Result<ByteBuffer>(std::unexpected(from.error()));
        if (!wirings)
            return std::unexpected(wirings.error());
        m_out.files.emplace_back(m_key + " sound wiring.bin", std::move(*wirings));
        return {};
    }

    const GameFiles& m_game;
    const json::Value& m_car;
    const Recordings& m_recordings;
    const std::string& m_key;
    OwnSounds m_out;
    std::set<std::uint32_t> m_taken;
    SoundNames m_names{m_key};
    std::set<std::string> m_commons;                            ///< How the names of the copied banks begin, in small letters.
    std::map<std::string, std::vector<std::string>> m_banksOf;  ///< By graph, in small letters.
    std::map<std::string, bool> m_isCopied;                     ///< By bank, in small letters.
    std::map<std::uint32_t, std::uint32_t> m_objects, m_wirings; ///< The game's record -> the copy.
    std::vector<FlaskRecord> m_records;
    std::vector<std::pair<std::string, ByteBuffer>> m_banks, m_graphs;
    std::string m_newLines;
};

} // namespace

std::vector<float> loopOf(const AudioClip& recording, double speed, std::size_t most)
{
    // The recording starts again at its end, without a click.
    std::vector<float> ring = mono(recording);
    const std::size_t overlap = std::min<std::size_t>(ring.size() / 4, recording.sampleRate / 10);
    for (std::size_t i = 0; i < overlap; ++i)
        ring[i] = std::lerp(ring[ring.size() - overlap + i], ring[i], static_cast<float>(i) / static_cast<float>(overlap));
    ring.resize(ring.size() - overlap);

    // The loop, too. Of all lengths a little shorter than this one, the one where its end goes on like its start: an engine must not
    // stumble there.
    const std::size_t longest = std::max(most / kPiece, std::size_t{1}) * kPiece, fading = std::min<std::size_t>(longest / 4, 4800);
    std::vector<float> loop = readAt(ring, speed, longest + fading);
    std::size_t length = longest;
    double likeness = -2;
    for (std::size_t tries = 0, at = longest; tries < 40 && at > longest / 2; ++tries, at -= kPiece) {
        double both = 0, start = 1e-9, end = 1e-9;
        for (std::size_t i = 0; i < fading; ++i) {
            both += double{loop[i]} * loop[at + i];
            start += double{loop[i]} * loop[i];
            end += double{loop[at + i]} * loop[at + i];
        }
        if (const double now = both / std::sqrt(start * end); now > likeness) {
            likeness = now;
            length = at;
        }
    }
    for (std::size_t i = 0; i < fading; ++i)
        loop[i] = std::lerp(loop[length + i], loop[i], static_cast<float>(i) / static_cast<float>(fading));
    loop.resize(length);
    return loop;
}

Result<OwnSounds> ownSounds(const GameFiles& game, const json::Value& car, const Recordings& recordings, const std::string& key)
{
    return Maker(game, car, recordings, key).make();
}

} // namespace viewer::games::blur
