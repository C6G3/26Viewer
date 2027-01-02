#include "CarSound.hpp"

#include "BafBank.hpp"

#include "viewer/core/ByteSource.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <cmath>

namespace viewer::games::blur {

namespace {

/// How loud the showroom plays the two halves of a rev (audio/dat/garageui_engine.dat and garageui_exhaust.dat): -8 dB, -3.4 dB.
constexpr float kEngineVolume = 0.398f, kExhaustVolume = 0.676f;
constexpr double kLongestRev = 3.2, kFading = 0.6; ///< Seconds.

/// The name of the sound: "Race_V8_Race".
std::string soundOf(const GameFiles& game, const json::Value& car)
{
    const GameFiles::Record* sound = game.linked(car["vehicleAudioEntity"]);
    const auto values = sound ? game.values(*sound) : Result<json::Value>(json::Value());
    const GameFiles::Record* wiring = values ? game.linked((*values)["EntityDef"]) : nullptr;
    return wiring ? wiring->name : "";
}

std::string withoutEnd(std::string name)
{
    for (const std::string_view end : {"_Race", "_AI"})
        if (name.size() > end.size() && name.ends_with(end))
            name.resize(name.size() - end.size());
    return name;
}

} // namespace

std::string engineOf(const GameFiles& game, const json::Value& car)
{
    std::string name = withoutEnd(soundOf(game, car));
    std::ranges::replace(name, '_', ' ');
    return name;
}

Result<AudioClip> showroomRev(const GameFiles& game, const json::Value& car)
{
    // Two engines have no rev of their own. The showroom plays that of another one, too (its CarPlayScript).
    std::string engine = withoutEnd(soundOf(game, car));
    if (engine == "Race_V8_BB")
        engine = "Ford_V8_BB";
    else if (engine == "Race_V10")
        engine = "Dodge_V10";
    auto file = game.read("audio/garageui.baf");
    if (!file)
        return std::unexpected(file.error());
    const auto bank = BafFormat().open(memorySource(std::move(*file)));
    if (!bank)
        return std::unexpected(bank.error());
    const auto part = [&](std::string_view what) -> Result<AudioClip> {
        const std::string wanted = toLower(engine + "_blip_" + std::string(what));
        const auto sounds = (*bank)->sounds();
        const auto found = std::ranges::find_if(sounds, [&](const SoundInfo& sound) { return toLower(sound.name) == wanted; });
        if (found == sounds.end())
            return fail(ErrorCode::NotFound, "the showroom has no sound for the engine {}", engine);
        return (*bank)->decode(static_cast<std::size_t>(found - sounds.begin()));
    };
    const auto motor = part("engine"), exhaust = part("exhaust");
    if (!motor)
        return motor;
    // The engine comes from the middle, with one channel, and the exhaust with two.
    std::vector<float> sum;
    for (const auto& [sound, volume] : {std::pair(&motor, kEngineVolume), std::pair(&exhaust, kExhaustVolume)}) {
        if (!*sound || (*sound)->sampleRate != motor->sampleRate || (*sound)->channels == 0)
            continue;
        const AudioClip& clip = **sound;
        sum.resize(std::max<std::size_t>(sum.size(), 2 * clip.frames()));
        for (std::size_t i = 0; i < 2 * clip.frames(); ++i)
            sum[i] += volume * clip.samples[i / 2 * clip.channels + std::min<std::size_t>(i % 2, clip.channels - 1u)];
    }
    AudioClip rev{motor->sampleRate, 2, {}};
    rev.samples.reserve(sum.size());
    for (const float value : sum)
        rev.samples.push_back(static_cast<std::int16_t>(std::clamp(std::lround(value), -32'768L, 32'767L)));
    return rev;
}

AudioClip shortRev(const AudioClip& recording)
{
    AudioClip rev = recording;
    const auto frames = static_cast<std::uint64_t>(kLongestRev * recording.sampleRate);
    if (recording.frames() <= frames || recording.channels == 0)
        return rev;
    rev.samples.resize(frames * recording.channels);
    const auto fading = static_cast<std::uint64_t>(kFading * recording.sampleRate);
    for (std::uint64_t i = 0; i < fading * recording.channels; ++i) {
        const std::size_t at = rev.samples.size() - 1 - i;
        const double volume = static_cast<double>(i / recording.channels) / static_cast<double>(fading);
        rev.samples[at] = static_cast<std::int16_t>(std::lround(rev.samples[at] * volume));
    }
    return rev;
}

// ---- names ---------------------------------------------------------------------------------------------------------

std::string SoundNames::likeKey(std::size_t length, std::string_view salt) const
{
    constexpr std::size_t kOwn = 3; // letters that depend on all of it: 46,656 of them
    constexpr std::string_view kLetters = "0123456789abcdefghijklmnopqrstuvwxyz";
    std::string out = m_key.substr(0, length > kOwn ? length - kOwn : 0);
    std::uint32_t number = PakArchive::nameHash(m_key + " " + std::string(salt));
    while (out.size() < length) {
        out += kLetters[number % kLetters.size()];
        number = number / static_cast<std::uint32_t>(kLetters.size()) + 7919;
    }
    return out;
}

void SoundNames::add(std::string_view name, std::string_view common)
{
    const std::string small = toLower(name), start = toLower(common);
    if (!start.empty() && small.starts_with(start))
        m_names.insert_or_assign(small, likeKey(start.size(), start) + std::string(name.substr(start.size())));
    else
        m_names.insert_or_assign(small, likeKey(name.size(), small));
}

std::string SoundNames::of(std::string_view name) const
{
    const auto known = m_names.find(toLower(name));
    return known != m_names.end() ? known->second : std::string(name);
}

std::string SoundNames::ofFile(std::string_view file) const
{
    const std::size_t dot = std::min(file.rfind('.'), file.size());
    return of(file.substr(0, dot)) + std::string(file.substr(dot));
}

void SoundNames::putIntoBank(ByteBuffer& bank) const
{
    constexpr std::size_t kName = 0x12, kLength = 32;
    if (bank.size() < kName + kLength)
        return;
    const std::string name = of(cstringAt(ByteSpan(bank).first(kName + kLength), kName));
    std::ranges::copy(asBytes(name), bank.begin() + kName);
}

void SoundNames::putIntoGraph(ByteBuffer& graph) const
{
    // Its texts are all at the end, one after the other.
    if (graph.size() < 12)
        return;
    for (std::size_t at = loadScalar<std::uint32_t>(graph, 8); at < graph.size();) {
        const std::string_view text = cstringAt(graph, at);
        const std::string name = of(text);
        const std::size_t next = at + text.size() + 1;
        std::ranges::copy(asBytes(name), graph.begin() + static_cast<std::ptrdiff_t>(at));
        at = next;
    }
}

std::string SoundNames::putIntoList(std::string_view list) const
{
    // "roadster_engine.dat,roadster.baf,Car_Common.baf,;"
    std::string out, word;
    for (const char c : list) {
        if (c != ',' && c != ';' && c != '\r' && c != '\n') {
            word += c;
            continue;
        }
        out += ofFile(word) + c;
        word.clear();
    }
    return out + ofFile(word);
}

} // namespace viewer::games::blur
