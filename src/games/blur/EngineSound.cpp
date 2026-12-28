#include "EngineSound.hpp"

#include "AudioEntity.hpp"
#include "BafBank.hpp"

#include "viewer/core/ByteSource.hpp"
#include "viewer/core/FileTypes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <string_view>

namespace viewer::games::blur {

namespace {

constexpr std::uint32_t kRate = 48'000;
constexpr std::size_t kStep = 480; ///< Volumes and speeds change a hundred times a second.
constexpr float kRevs = 10'000;    ///< The graphs count revs in units of this.

/// The game's 27 engines in the showroom, recorded in the running game: the engine that far behind the exhaust, and their loudest quarter
/// of a second. With the engine in front a car sounds thin, and to the ear much louder than the others.
constexpr float kEngineBehind = -14, kLoudest = -15; // decibels

using Values = std::vector<float>;                 ///< One for each step of the time.
using Stereo = std::vector<std::array<float, 2>>;

float fromDecibels(float value) noexcept { return std::pow(10.0f, value / 20); }

/// The kinds of components that matter here (AudioEntity.cpp has them all).
enum Kind : std::uint32_t {
    kNumber = 0x00,
    kCurve = 0x15,
    kLowPass = 0x1A,
    kSum = 0x24,
    kProduct = 0x25,
    kExponent = 0x28,
    kSpring = 0x2D,
    kEnvelope = 0x34,
    kArray = 0x37,
    kMonoLoop = 0x3F,
    kStereoLoop = 0x40,
    kMonoMixer = 0x44,
    kMonoToStereoMixer = 0x45,
    kStereoMixer = 0x49,
};

bool isLoop(const AudioEntity::Component& part) noexcept { return part.type == kMonoLoop || part.type == kStereoLoop; }

/// A graph with its values. Places count from the end of a component's name, as its fields do.
struct Graph {
    ByteBuffer data;
    AudioEntity parts;

    [[nodiscard]] static Result<Graph> open(ByteBuffer file)
    {
        auto parts = parseAudioEntity(file);
        if (!parts)
            return std::unexpected(parts.error());
        return Graph{std::move(file), std::move(*parts)};
    }

    template <typename T>
    [[nodiscard]] T load(std::size_t at) const noexcept
    {
        return at + sizeof(T) <= data.size() ? loadScalar<T>(ByteSpan(data), at) : T{};
    }
    [[nodiscard]] float number(std::size_t at) const noexcept { return load<float>(at); }
    [[nodiscard]] std::size_t count(std::size_t at) const noexcept { return load<std::uint16_t>(at); }
    [[nodiscard]] std::string text(std::size_t at) const
    {
        const std::size_t place = parts.poolOffset + load<std::uint32_t>(at);
        return place < data.size() ? std::string(cstringAt(ByteSpan(data), place)) : std::string();
    }
    /// The component that a value comes from. Null: it is a fixed number.
    [[nodiscard]] const AudioEntity::Component* source(std::size_t at) const noexcept
    {
        const std::size_t index = count(at);
        return index < parts.components.size() ? &parts.components[index] : nullptr;
    }
    [[nodiscard]] const AudioEntity::Component* named(std::string_view name) const noexcept
    {
        const auto found = std::ranges::find(parts.components, name, &AudioEntity::Component::name);
        return found != parts.components.end() ? &*found : nullptr;
    }
    /// A number in the component of this name.
    [[nodiscard]] float numberIn(std::string_view name, std::size_t place, float otherwise = 0) const noexcept
    {
        const auto* part = named(name);
        return part ? number(part->offset + 8 + place) : otherwise;
    }
};

std::size_t placeOf(const AudioEntity::Component& part) noexcept { return part.offset + 8; }

/// The sounds that the loops of a graph name, in small letters: bank, then sound.
using Sounds = std::map<std::pair<std::string, std::string>, AudioClip>;

/// Works out what a graph does while the revs and the throttle change: the volume and the speed of its loops.
class Player {
public:
    Player(const Graph& graph, const Sounds& sounds, const std::map<std::string, Values, std::less<>>& inputs, std::size_t steps)
        : m_graph(graph), m_sounds(sounds), m_inputs(inputs), m_steps(steps)
    {
    }

    /// The sum of what a mixer gets, with the volume of every channel and its own. Silence if there is none of this name.
    Stereo mixer(std::string_view name)
    {
        Stereo out(m_steps * kStep);
        const auto* part = m_graph.named(name);
        const std::size_t size = !part ? 0 : part->type == kMonoMixer ? 20 : part->type == kMonoToStereoMixer ? 36 : part->type == kStereoMixer ? 68 : 0;
        if (size == 0)
            return out;
        const std::size_t at = placeOf(*part);
        std::size_t channel = at + 0x14 + 4 * m_graph.count(at + 0x10);
        for (std::size_t i = 0; i < m_graph.count(at + 0x12); ++i, channel += size)
            if (const auto* loop = m_graph.source(channel + size - 4); loop && isLoop(*loop))
                add(*loop, volume(channel), out);
        const Values own = volume(at);
        for (std::size_t i = 0; i < out.size(); ++i)
            for (float& side : out[i])
                side *= own[i / kStep];
        return out;
    }

private:
    /// Decibels and a factor behind them.
    Values volume(std::size_t at)
    {
        Values out = value(at + 8);
        const Values level = value(at);
        for (std::size_t i = 0; i < m_steps; ++i)
            out[i] *= fromDecibels(level[i]);
        return out;
    }

    /// A number that may come from another component.
    Values value(std::size_t at)
    {
        const auto* source = m_graph.source(at);
        return source ? output(source) : Values(m_steps, m_graph.number(at + 4));
    }

    Values output(const AudioEntity::Component* part)
    {
        if (!part)
            return Values(m_steps, 0.0f);
        if (const auto input = m_inputs.find(part->name); input != m_inputs.end())
            return input->second;
        const auto [known, isNew] = m_outputs.try_emplace(part, m_steps, 0.0f); // (one that goes in a circle gives nothing)
        if (!isNew)
            return known->second;
        Values out = workedOut(*part);
        m_outputs.insert_or_assign(part, out);
        return out;
    }

    Values workedOut(const AudioEntity::Component& part)
    {
        const std::size_t at = placeOf(part);
        Values out(m_steps, 0.0f);
        switch (part.type) {
        case kNumber: std::ranges::fill(out, m_graph.number(at)); break;
        case kCurve: {
            const Values given = output(m_graph.source(at));
            std::vector<float> xs;
            std::vector<Values> ys;
            for (std::size_t i = 0; i < m_graph.count(at + 0x0C); ++i) {
                xs.push_back(m_graph.number(at + 0x10 + 12 * i));
                ys.push_back(value(at + 0x14 + 12 * i));
            }
            if (xs.empty())
                break;
            for (std::size_t s = 0; s < m_steps; ++s) {
                const auto next = static_cast<std::size_t>(std::ranges::lower_bound(xs, given[s]) - xs.begin());
                if (next == 0 || next == xs.size()) {
                    out[s] = ys[std::min(next, xs.size() - 1)][s];
                    continue;
                }
                const float share = (given[s] - xs[next - 1]) / std::max(xs[next] - xs[next - 1], 1e-9f);
                out[s] = std::lerp(ys[next - 1][s], ys[next][s], share);
            }
            break;
        }
        case kSum:
        case kProduct:
            for (std::size_t i = 0; i < m_graph.count(at); ++i) {
                const Values item = value(at + 4 + 8 * i);
                for (std::size_t s = 0; s < m_steps; ++s)
                    out[s] = i == 0 ? item[s] : part.type == kSum ? out[s] + item[s] : out[s] * item[s];
            }
            break;
        case kArray: { // one of its items, chosen by a number
            const Values chosen = output(m_graph.source(at));
            std::vector<Values> items;
            for (std::size_t i = 0; i < m_graph.count(at + 0x0C); ++i)
                items.push_back(value(at + 0x10 + 8 * i));
            for (std::size_t s = 0; s < m_steps && !items.empty(); ++s)
                out[s] = items[static_cast<std::size_t>(std::clamp(chosen[s] - m_graph.number(at + 8), 0.0f, static_cast<float>(items.size() - 1)))][s];
            break;
        }
        case kExponent:
            out = output(m_graph.source(at));
            for (float& one : out)
                one = std::pow(std::max(one, 0.0f), m_graph.number(at + 8));
            break;
        case kEnvelope:
        case kSpring:
        case kLowPass: out = output(m_graph.source(at)); break; // (they only make a value smoother)
        default: break;
        }
        return out;
    }

    /// What a looping sound plays. The game fades it in again whenever it starts over.
    void add(const AudioEntity::Component& loop, Values volume, Stereo& out)
    {
        const std::size_t at = placeOf(loop);
        const auto found = m_sounds.find({toLower(m_graph.text(at)), toLower(m_graph.text(at + 4))});
        if (found == m_sounds.end() || found->second.frames() < 2)
            return;
        const AudioClip& sound = found->second;
        const Values speed = value(at + 0x10), level = value(at + 0x18), factor = value(at + 0x20);
        for (std::size_t s = 0; s < m_steps; ++s)
            volume[s] *= factor[s] * fromDecibels(level[s]);
        if (std::ranges::max(volume) < 1e-4f)
            return;
        const auto frames = static_cast<double>(sound.frames());
        const double faster = static_cast<double>(sound.sampleRate) / kRate;
        double place = 0;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const std::size_t step = i / kStep, next = std::min(step + 1, m_steps - 1);
            const float share = static_cast<float>(i % kStep) / static_cast<float>(kStep);
            place = std::fmod(place + std::max(std::lerp(speed[step], speed[next], share), 0.0f) * faster, frames);
            const float loud = std::lerp(volume[step], volume[next], share);
            if (loud == 0)
                continue;
            const auto here = static_cast<std::size_t>(place), after = here + 1 < sound.frames() ? here + 1 : 0;
            const auto between = static_cast<float>(place - static_cast<double>(here));
            const float fadedIn = 1 - std::pow(0.9025f, static_cast<float>(here / 64 + 1));
            for (std::size_t side = 0; side < 2; ++side) {
                const std::size_t channel = std::min<std::size_t>(side, sound.channels - 1u);
                const auto sample = [&](std::size_t frame) { return static_cast<float>(sound.samples[frame * sound.channels + channel]) / 32768; };
                out[i][side] += std::lerp(sample(here), sample(after), between) * loud * fadedIn;
            }
        }
    }

    const Graph& m_graph;
    const Sounds& m_sounds;
    const std::map<std::string, Values, std::less<>>& m_inputs;
    std::size_t m_steps;
    std::map<const AudioEntity::Component*, Values> m_outputs;
};

/// A filter of the second order.
struct Filter {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;

    /// Without what is below or above a frequency, and louder or quieter around one.
    static Filter lowCut(double hertz) { return made(hertz, std::numbers::sqrt2 / 2, [](double c, double, double) { return std::array{(1 + c) / 2, -(1 + c), (1 + c) / 2, 0.0}; }); }
    static Filter highCut(double hertz) { return made(hertz, std::numbers::sqrt2 / 2, [](double c, double, double) { return std::array{(1 - c) / 2, 1 - c, (1 - c) / 2, 0.0}; }); }
    static Filter bell(double hertz, double decibels)
    {
        const double gain = std::pow(10.0, decibels / 40);
        return made(hertz, 0.5, [gain](double c, double alpha, double) { return std::array{1 + alpha * gain, -2 * c, 1 - alpha * gain, gain}; });
    }

    void run(Stereo& sound) const
    {
        for (std::size_t side = 0; side < 2; ++side) {
            double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for (auto& sample : sound) {
                const double x = sample[side], y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1, x1 = x, y2 = y1, y1 = y;
                sample[side] = static_cast<float>(y);
            }
        }
    }

private:
    template <typename Top>
    static Filter made(double hertz, double q, const Top& top)
    {
        if (hertz <= 0 || hertz >= kRate / 2.0)
            return {};
        const double turn = 2 * std::numbers::pi * hertz / kRate, c = std::cos(turn), alpha = std::sin(turn) / (2 * q);
        const auto [b0, b1, b2, gain] = top(c, alpha, 0.0);
        const double under = gain > 0 ? alpha / gain : alpha, a0 = 1 + under;
        return {b0 / a0, b1 / a0, b2 / a0, -2 * c / a0, (1 - under) / a0};
    }
};

/// How loud it is to the ear (ITU-R BS.1770), as a root mean square.
float loudness(Stereo sound)
{
    Filter{1.53512486, -2.69169619, 1.19839281, -1.69065929, 0.73248077}.run(sound);
    Filter{1, -2, 1, -1.99004745, 0.99007225}.run(sound);
    double sum = 0;
    for (const auto& sample : sound)
        sum += double{sample[0]} * sample[0] + double{sample[1]} * sample[1];
    return static_cast<float>(std::sqrt(sum / static_cast<double>(std::max<std::size_t>(sound.size(), 1))));
}

float valueAt(const std::vector<Revving::Point>& line, float time)
{
    if (line.empty())
        return 1;
    const auto next = std::ranges::lower_bound(line, time, {}, &Revving::Point::at);
    if (next == line.begin() || next == line.end())
        return next == line.end() ? line.back().value : line.front().value;
    const Revving::Point& before = *std::prev(next);
    return std::lerp(before.value, next->value, (time - before.at) / std::max(next->at - before.at, 1e-6f));
}

/// As loud as the game's cars are there, and rounded where it is too loud.
AudioClip finished(Stereo& sound)
{
    constexpr std::size_t kWindow = kRate / 4;
    double sum = 0, most = 1e-12;
    for (std::size_t i = 0; i < sound.size(); ++i) {
        const auto power = [&](std::size_t at) { return (double{sound[at][0]} * sound[at][0] + double{sound[at][1]} * sound[at][1]) / 2; };
        sum += power(i) - (i >= kWindow ? power(i - kWindow) : 0);
        most = std::max(most, sum / kWindow);
    }
    const float gain = fromDecibels(kLoudest) / static_cast<float>(std::sqrt(most));
    AudioClip out;
    out.sampleRate = kRate;
    out.channels = 2;
    out.samples.reserve(2 * sound.size());
    for (const auto& sample : sound)
        for (const float side : sample)
            out.samples.push_back(static_cast<std::int16_t>(std::lround(std::tanh(side * gain) * 32767)));
    return out;
}

} // namespace

struct EngineSound::Parts {
    Graph engine, exhaust;
    Sounds sounds;
};

Result<EngineSound> EngineSound::open(const std::string& engine, const std::string& exhaust, const Read& read)
{
    auto parts = std::make_shared<Parts>();
    for (const auto& [file, graph] : {std::pair(&engine, &parts->engine), std::pair(&exhaust, &parts->exhaust)}) {
        auto data = read("audio/dat/" + *file);
        auto opened = data ? Graph::open(std::move(*data)) : Result<Graph>(std::unexpected(data.error()));
        if (!opened)
            return fail(opened.error().code, "{} can't be read: {}", *file, opened.error().message);
        *graph = std::move(*opened);
        std::map<std::string, std::set<std::string>> wanted;
        for (const AudioEntity::Component& part : graph->parts.components)
            if (isLoop(part))
                wanted[toLower(graph->text(placeOf(part)))].insert(toLower(graph->text(placeOf(part) + 4)));
        for (const auto& [name, sounds] : wanted) {
            auto bytes = read("audio/" + name + ".baf");
            if (!bytes)
                continue; // (one of the game's names a bank that isn't there)
            const auto bank = BafFormat().open(memorySource(std::move(*bytes)));
            if (!bank)
                return fail(bank.error().code, "{}.baf can't be read: {}", name, bank.error().message);
            for (std::size_t i = 0; i < (*bank)->sounds().size(); ++i) {
                const std::string sound = toLower((*bank)->sounds()[i].name);
                if (!sounds.contains(sound) || parts->sounds.contains({name, sound}))
                    continue;
                if (auto clip = (*bank)->decode(i); clip && clip->channels > 0)
                    parts->sounds.emplace(std::pair(name, sound), std::move(*clip));
            }
        }
    }
    EngineSound out;
    out.m_parts = std::move(parts);
    return out;
}

float EngineSound::highestRevs() const noexcept
{
    // A curve says how fast a loop is played for the revs: at its last point these revs, that much faster than recorded.
    float highest = 0;
    for (const Graph* graph : {&m_parts->engine, &m_parts->exhaust})
        for (const AudioEntity::Component& part : graph->parts.components) {
            const auto* curve = isLoop(part) ? graph->source(placeOf(part) + 0x10) : nullptr;
            const auto* input = curve && curve->type == kCurve ? graph->source(placeOf(*curve)) : nullptr;
            const std::size_t points = input && input->name == "RPMInput" ? graph->count(placeOf(*curve) + 0x0C) : 0;
            if (points == 0)
                continue;
            const std::size_t last = placeOf(*curve) + 0x10 + 12 * (points - 1);
            if (const float faster = graph->number(last + 8); faster > 0)
                highest = std::max(highest, graph->number(last) / faster * kRevs);
        }
    return highest;
}

Result<AudioClip> EngineSound::inShowroom(const Revving& how) const
{
    if (how.revs.empty())
        return fail(ErrorCode::InvalidFormat, "nobody touches the pedal");
    const auto steps = static_cast<std::size_t>(how.revs.back().at * kRate / kStep);
    const float limit = highestRevs() / kRevs, most = how.isToLimit && limit > 0 ? limit : 1.0f;
    std::map<std::string, Values, std::less<>> inputs{
        {"RPMInput", Values(steps)}, {"ThrottleAdjustedInput", Values(steps)}, {"ForcedInductionInput", Values(steps, 1.0f)},
        {"CarOverallDamageLevelInput", Values(steps, 2.0f)}};
    for (std::size_t i = 0; i < steps; ++i) {
        const float time = static_cast<float>(i * kStep) / static_cast<float>(kRate);
        inputs["RPMInput"][i] = valueAt(how.revs, time) * most;
        inputs["ThrottleAdjustedInput"][i] = valueAt(how.throttle, time);
    }

    const Graph& engine = m_parts->engine;
    Player front(engine, m_parts->sounds, inputs, steps), behind(m_parts->exhaust, m_parts->sounds, inputs, steps);
    Stereo motor = front.mixer("EngineMixer");
    Filter::lowCut(engine.numberIn("EngineFilter", 4)).run(motor);
    Filter::bell(engine.numberIn("EngineEQ", 4, 1000), engine.numberIn("EngineEQ", 0x24)).run(motor);
    Stereo intake = front.mixer("InductionMixer");
    Filter::highCut(960).run(intake);
    const Stereo charger = front.mixer("SuperchargerMixer");
    Stereo exhaust = behind.mixer("ExhaustMixer");
    Filter::lowCut(28).run(exhaust); // with all of its bass
    for (std::size_t i = 0; i < motor.size(); ++i)
        for (std::size_t side = 0; side < 2; ++side)
            motor[i][side] += intake[i][side] + charger[i][side];

    const float loudExhaust = loudness(exhaust), loudMotor = loudness(motor);
    if (loudExhaust <= 0 && loudMotor <= 0)
        return fail(ErrorCode::Unsupported, "this engine has no loops that can be played");
    const float gain = loudMotor <= 0 ? 0 : loudExhaust <= 0 ? 1 : loudExhaust * fromDecibels(kEngineBehind) / loudMotor;
    for (std::size_t i = 0; i < motor.size(); ++i) {
        const float volume = valueAt(how.volume, static_cast<float>(i) / static_cast<float>(kRate));
        for (std::size_t side = 0; side < 2; ++side)
            motor[i][side] = (exhaust[i][side] + motor[i][side] * gain) * volume;
    }
    return finished(motor);
}

AudioClip asLoudAsInShowroom(const AudioClip& recording)
{
    if (recording.channels == 0 || recording.sampleRate == 0)
        return recording;
    Stereo sound(static_cast<std::size_t>(static_cast<double>(recording.frames()) * kRate / recording.sampleRate));
    for (std::size_t i = 0; i < sound.size(); ++i) {
        const double place = static_cast<double>(i) * recording.sampleRate / kRate;
        const auto here = static_cast<std::size_t>(place), after = std::min<std::size_t>(here + 1, recording.frames() - 1);
        for (std::size_t side = 0; side < 2; ++side) {
            const std::size_t channel = std::min<std::size_t>(side, recording.channels - 1u);
            const auto sample = [&](std::size_t frame) { return static_cast<float>(recording.samples[frame * recording.channels + channel]) / 32768; };
            sound[i][side] = std::lerp(sample(here), sample(after), static_cast<float>(place - static_cast<double>(here)));
        }
    }
    return finished(sound);
}

} // namespace viewer::games::blur
