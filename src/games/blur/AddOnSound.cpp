// How an add-on's car revs in the showroom. The game has a finished recording there for each of its engines (CarSound.hpp), and the plugin
// plays audio/showroom.wav of an add-on in the place of it. Such a sound can also be made of what an engine plays in a race.

#include "AddOnRecords.hpp"
#include "CarSound.hpp"
#include "EngineSound.hpp"

#include "viewer/core/FileTypes.hpp"
#include "viewer/core/RandomAccessFile.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace viewer::games::blur {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kShowroom = "audio/showroom.wav", kReadme = "audio/README.txt";

/// Once is what every car of the game does there: it is loudest at once, and then dies away.
const Revving& revving(RevStyle style)
{
    static const Revving kOnce{
        .revs = {{0, 0.11f}, {0.1f, 0.25f}, {0.34f, 0.53f}, {0.46f, 0.54f}, {0.9f, 0.47f}, {1.5f, 0.36f}, {2.2f, 0.25f}, {3, 0.15f}, {3.9f, 0.085f}},
        .throttle = {{0, 0.7f}, {0.05f, 1}, {0.4f, 1}, {0.5f, 0.55f}, {1.5f, 0.35f}, {2.6f, 0.2f}, {3.4f, 0}, {3.9f, 0}},
        .volume = {{0, 0}, {0.03f, 1.2f}, {0.3f, 1}, {1.2f, 0.9f}, {2.4f, 0.75f}, {3, 0.6f}, {3.5f, 0.4f}, {3.9f, 0}}};
    static const Revving kTwice{
        .revs = {{0, 0.11f}, {0.1f, 0.24f}, {0.3f, 0.46f}, {0.4f, 0.46f}, {0.75f, 0.36f}, {1.1f, 0.26f}, {1.2f, 0.3f}, {1.48f, 0.55f}, {1.6f, 0.56f},
                 {2.05f, 0.48f}, {2.65f, 0.37f}, {3.35f, 0.25f}, {4.15f, 0.15f}, {5, 0.085f}},
        .throttle = {{0, 0.7f}, {0.05f, 1}, {0.34f, 1}, {0.44f, 0.45f}, {1.05f, 0.25f}, {1.15f, 1}, {1.54f, 1}, {1.64f, 0.55f}, {2.65f, 0.35f}, {3.75f, 0.2f},
                     {4.5f, 0}, {5, 0}},
        .volume = {{0, 0}, {0.03f, 1.1f}, {0.3f, 0.95f}, {1.05f, 0.75f}, {1.2f, 1.1f}, {1.5f, 1}, {2.4f, 0.9f}, {3.5f, 0.75f}, {4.1f, 0.6f}, {4.6f, 0.4f}, {5, 0}}};
    static const Revving kFull{
        .revs = {{0, 0.12f}, {0.5f, 0.2f}, {2.6f, 0.94f}, {3, 0.95f}, {3.5f, 0.8f}, {4.3f, 0.55f}, {5.1f, 0.36f}, {5.9f, 0.22f}, {6.6f, 0.13f}},
        .throttle = {{0, 0.6f}, {0.15f, 1}, {3, 1}, {3.1f, 0.4f}, {4.5f, 0.25f}, {5.6f, 0}, {6.6f, 0}},
        .volume = {{0, 0}, {0.05f, 0.8f}, {1, 0.9f}, {2.6f, 1}, {4.3f, 0.85f}, {5.4f, 0.65f}, {6.1f, 0.4f}, {6.6f, 0}},
        .isToLimit = true};
    return style == RevStyle::Twice ? kTwice : style == RevStyle::Full ? kFull : kOnce;
}

const ByteBuffer* fileIn(const AddOnFiles& files, std::string_view path)
{
    const std::string wanted = toLower(path);
    const auto found = std::ranges::find_if(files.files, [&](const auto& file) { return toLower(file.first) == wanted; });
    return found != files.files.end() ? &found->second : nullptr;
}

/// The engine that a car is wired to, of the add-on or of the game.
Result<EngineSound> engineOf(const json::Value& car, const AddOnRecords& records, const AddOnFiles& files, const GameFiles& game)
{
    std::string engine, exhaust;
    for (const std::uint32_t id : flaskLinks(records.behind(records.behind(car["vehicleAudioEntity"])["EntityDef"]))) {
        const json::Value object = records.values(id);
        const std::string& file = object["filename"].asString();
        if (toLower(file).ends_with("_engine.dat"))
            engine = file;
        else if (toLower(file).ends_with("_exhaust.dat"))
            exhaust = file;
    }
    if (engine.empty() || exhaust.empty())
        return fail(ErrorCode::NotFound, "nothing says how its engine sounds");
    return EngineSound::open(engine, exhaust, [&](const std::string& path) -> Result<ByteBuffer> {
        const ByteBuffer* own = fileIn(files, path);
        return own ? Result<ByteBuffer>(*own) : game.read(path);
    });
}

Result<AudioClip> soundOf(const GameFiles& game, const AddOnFiles& files, const json::Value& car, const AddOnRecords& records, RevStyle style)
{
    if (style == RevStyle::Recorded) {
        auto rev = showroomRev(game, car);
        return rev ? rev : fail(rev.error().code, "the game has no recording of this engine, because the engine is not from the game");
    }
    if (style == RevStyle::AsIs) {
        if (const ByteBuffer* own = fileIn(files, kShowroom))
            return audio::decodeWav(*own);
        if (auto rev = showroomRev(game, car))
            return rev;
    }
    const auto engine = engineOf(car, records, files, game);
    return engine ? engine->inShowroom(revving(style)) : std::unexpected(engine.error());
}

Result<AudioClip> recording(ByteSpan file)
{
    const auto clip = audio::decodeWav(file);
    return clip ? asLoudAsInShowroom(shortRev(*clip)) : clip;
}

std::string text(const fs::path& path)
{
    const auto letters = path.u8string();
    return {reinterpret_cast<const char*>(letters.data()), letters.size()};
}

class Rev final : public AddOnRev {
public:
    static Result<std::unique_ptr<AddOnRev>> open(const fs::path& install, const fs::path& place)
    {
        const auto files = readAddOn(place);
        if (!files)
            return std::unexpected(files.error());
        const auto game = GameFiles::open(install);
        if (!game)
            return std::unexpected(game.error());
        const AddOnRecords records(*game, *files);
        const auto car = records.car();
        if (!car)
            return std::unexpected(car.error());
        auto made = std::make_unique<Rev>();
        made->m_place = place;
        if (auto now = viewer::games::blur::soundOf(*game, *files, *car, records, RevStyle::AsIs))
            made->m_now = std::move(*now);
        if (engineOf(*car, records, *files, *game))
            made->m_own.push_back({text(place), "Its own engine", "This add-on"});
        for (const auto& [path, data] : files->files) {
            const std::string small = toLower(path);
            if (small == kShowroom)
                made->m_file = path;
            else if (small == toLower(kReadme))
                made->m_readme = {path, data};
            else if (small.starts_with("audio/") && small.ends_with(".wav"))
                made->m_own.push_back({text(place) + "|" + path, path.substr(path.rfind('/') + 1), "This add-on"});
        }
        return made;
    }

    const AudioClip& now() const noexcept override { return m_now; }
    const std::vector<AddOnStart>& own() const noexcept override { return m_own; }

    Result<void> save(const AudioClip& sound) override
    {
        if (sound.samples.empty())
            return fail(ErrorCode::InvalidFormat, "there is no sound");
        AddOnFiles changed;
        changed.files.emplace_back(m_file, audio::encodeWav(sound));
        // The text beside it says what the old one was made of.
        std::string words(reinterpret_cast<const char*>(m_readme.second.data()), m_readme.second.size());
        const std::size_t from = words.find(" This file was made from "), to = words.find_first_of("\r\n", std::min(from, words.size()));
        if (from != std::string::npos && to != std::string::npos) {
            words.erase(from, to - from);
            const ByteSpan bytes = asBytes(words);
            m_readme.second.assign(bytes.begin(), bytes.end());
            changed.files.push_back(m_readme);
        }
        if (auto done = changeAddOnFiles(m_place, changed); !done)
            return done;
        m_now = sound;
        return {};
    }

private:
    fs::path m_place;
    AudioClip m_now;
    std::vector<AddOnStart> m_own;
    std::string m_file{kShowroom};
    std::pair<std::string, ByteBuffer> m_readme;
};

} // namespace

Result<std::unique_ptr<AddOnRev>> BlurAddOnTools::rev(const fs::path& install, const fs::path& place) const
{
    return guarded([&] { return Rev::open(install, place); });
}

Result<AudioClip> BlurAddOnTools::revOf(const fs::path& install, const std::string& from, RevStyle style) const
{
    return guarded([&]() -> Result<AudioClip> {
        const std::size_t bar = std::min(from.find('|'), from.size());
        const fs::path place(std::u8string(from.begin(), from.begin() + static_cast<std::ptrdiff_t>(bar)));
        if (place.is_absolute() && toLower(text(place.extension())) == ".wav") {
            const auto file = readFile(place);
            return file ? recording(*file) : std::unexpected(file.error());
        }
        const auto files = place.is_absolute() ? readAddOn(place) : AddOnFiles();
        if (!files)
            return std::unexpected(files.error());
        if (bar < from.size()) {
            const ByteBuffer* file = fileIn(*files, std::string_view(from).substr(bar + 1));
            return file ? recording(*file) : fail(ErrorCode::NotFound, "{} isn't in {}", from.substr(bar + 1), text(place.filename()));
        }
        const auto game = GameFiles::open(install);
        if (!game)
            return std::unexpected(game.error());
        const AddOnRecords records(*game, *files);
        if (place.is_absolute()) {
            const auto car = records.car();
            return car ? soundOf(*game, *files, *car, records, style) : std::unexpected(car.error());
        }
        const GameFiles::Record* record = game->find("AmaxVehicle", from);
        if (!record)
            return fail(ErrorCode::NotFound, "the game has no car {}", from);
        const auto car = game->values(*record);
        return car ? soundOf(*game, *files, *car, records, style) : std::unexpected(car.error());
    });
}

} // namespace viewer::games::blur
