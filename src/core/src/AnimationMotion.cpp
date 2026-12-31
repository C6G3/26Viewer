// What the parts of an animation do, worked out from its keys: how far they turn, around what, how far they move, and when.

#include "viewer/core/Animation.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace viewer::anim {

namespace {

using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>;
using Channel = Animation::Channel;

// Less than this is only how the file rounds its numbers.
constexpr float kStillDegrees = 0.1f, kStillMetres = 0.0005f, kStillScale = 0.001f;

Vec3 operator-(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 operator+(const Vec3& a, const Vec3& b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
Vec3 operator*(const Vec3& a, float f) { return {a[0] * f, a[1] * f, a[2] * f}; }
float dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float length(const Vec3& a) { return std::sqrt(dot(a, a)); }
Vec3 cross(const Vec3& a, const Vec3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
Vec3 firstThree(const Quat& v) { return {v[0], v[1], v[2]}; }

/// How one gets from a rotation to another one: around which line, seen from outside, and how far (0 to 180 degrees).
struct Turn {
    Vec3 axis{};
    float degrees = 0;
};
Turn between(const Quat& from, const Quat& to)
{
    const Matrix43 turned = multiply(inverse(toMatrix({.rotation = from})), toMatrix({.rotation = to}));
    Quat q = decompose(turned).rotation;
    if (q[3] < 0) // the same rotation, the short way round
        for (float& value : q)
            value = -value;
    const float sine = length(firstThree(q));
    if (sine < 1e-6f)
        return {};
    return {firstThree(q) * (1 / sine), 2 * std::atan2(sine, q[3]) * 180 / std::numbers::pi_v<float>};
}

/// The place in a list of keys that differs from the one at `where`, looked for from the front or from the back.
template <class Differs>
void widen(PartMotion& motion, const Channel& channel, float fps, bool& isFirst, Differs differs)
{
    const std::size_t count = channel.frames.size();
    std::size_t begins = 0, ends = count - 1;
    while (begins + 1 < count && !differs(channel.values[begins + 1], channel.values.front()))
        ++begins;
    while (ends > begins && !differs(channel.values[ends - 1], channel.values.back()))
        --ends;
    const float from = channel.frames[begins] / fps, to = channel.frames[ends] / fps;
    motion.from = isFirst ? from : std::min(motion.from, from);
    motion.to = isFirst ? to : std::max(motion.to, to);
    isFirst = false;
}

Quat rotationAt(const Channel& channel, float frame)
{
    const auto after = std::ranges::upper_bound(channel.frames, frame);
    if (after == channel.frames.begin())
        return channel.values.front();
    if (after == channel.frames.end())
        return channel.values.back();
    const auto next = static_cast<std::size_t>(after - channel.frames.begin());
    const float share = (frame - channel.frames[next - 1]) / (channel.frames[next] - channel.frames[next - 1]);
    return slerp(channel.values[next - 1], channel.values[next], share);
}

/// A door's origin moves, too, when its hinge is somewhere else. The point of the line it turns around, if one explains all of its movement.
std::optional<Vec3> hingeOf(const Channel& turns, const Channel& moves, const Vec3& axis)
{
    const Vec3 start = firstThree(moves.values.front());
    // Where it has turned farthest, but less than halfway round, the point is known best.
    std::optional<Vec3> hinge;
    float most = 5;
    for (std::size_t i = 0; i < moves.frames.size(); ++i) {
        const Turn turn = between(turns.values.front(), rotationAt(turns, moves.frames[i]));
        if (turn.degrees <= most || turn.degrees > 175)
            continue;
        most = turn.degrees;
        const Vec3 end = firstThree(moves.values[i]), way = end - start;
        const float half = turn.degrees / 2 * std::numbers::pi_v<float> / 180;
        hinge = (start + end) * 0.5f + cross(turn.axis, way) * (0.5f / std::tan(half));
        hinge = *hinge - axis * dot(*hinge - start, axis); // of all points of the line the one beside the part
    }
    if (!hinge)
        return std::nullopt;
    for (std::size_t i = 0; i < moves.frames.size(); ++i) {
        const Matrix43 turned = multiply(inverse(toMatrix({.rotation = turns.values.front()})), toMatrix({.rotation = rotationAt(turns, moves.frames[i])}));
        const Vec3 expected = *hinge + rotate(turned, start - *hinge);
        if (length(expected - firstThree(moves.values[i])) > 0.004f)
            return std::nullopt;
    }
    return hinge;
}

} // namespace

std::vector<PartMotion> motionsOf(const Animation& animation)
{
    const float fps = animation.fps > 0 ? animation.fps : 30.0f;
    std::vector<PartMotion> motions;
    for (const std::string& bone : animation.bones) {
        PartMotion motion{.part = bone};
        const auto channelOf = [&](Animation::Kind kind) -> const Channel* {
            const auto found = std::ranges::find_if(animation.channels, [&](const Channel& c) { return c.kind == kind && c.bone == bone && c.values.size() > 1; });
            return found != animation.channels.end() ? &*found : nullptr;
        };
        const Channel* turns = channelOf(Animation::Kind::Rotation);
        const Channel* moves = channelOf(Animation::Kind::Position);
        const Channel* grows = channelOf(Animation::Kind::Scale);
        bool isFirst = true;
        if (turns) {
            Turn farthest;
            for (const Quat& value : turns->values)
                if (const Turn turn = between(turns->values.front(), value); turn.degrees > farthest.degrees)
                    farthest = turn;
            // One that spins turns farther than any two of its poses are apart. That only makes sense around one line.
            float now = 0, most = 0;
            bool isOneLine = true;
            for (std::size_t i = 1; i < turns->values.size(); ++i) {
                const Turn step = between(turns->values[i - 1], turns->values[i]);
                const float along = dot(step.axis, farthest.axis);
                isOneLine = isOneLine && (step.degrees < 1 || std::abs(along) > 0.985f);
                now += step.degrees * along;
                most = std::abs(now) > std::abs(most) ? now : most;
            }
            if (farthest.degrees > kStillDegrees) {
                motion.degrees = isOneLine ? std::max(std::abs(most), farthest.degrees) : farthest.degrees;
                if (isOneLine)
                    motion.axis = farthest.axis * (most < 0 ? -1.0f : 1.0f);
                motion.returns = between(turns->values.front(), turns->values.back()).degrees < 0.5f;
                widen(motion, *turns, fps, isFirst, [](const Quat& a, const Quat& b) { return between(a, b).degrees > kStillDegrees; });
            }
        }
        if (moves) {
            const Vec3 start = firstThree(moves->values.front());
            for (const Quat& value : moves->values)
                if (const Vec3 way = firstThree(value) - start; length(way) > std::max(motion.metres, kStillMetres)) {
                    motion.metres = length(way);
                    motion.way = way;
                }
            if (motion.metres > 0) {
                motion.returns = motion.returns && length(firstThree(moves->values.back()) - start) < 0.002f;
                widen(motion, *moves, fps, isFirst, [](const Quat& a, const Quat& b) { return length(firstThree(a) - firstThree(b)) > kStillMetres; });
                if (motion.degrees > 0 && length(motion.axis) > 0)
                    motion.hinge = hingeOf(*turns, *moves, motion.axis);
            }
        }
        if (grows) {
            const Vec3 start = firstThree(grows->values.front());
            float most = kStillScale;
            const auto change = [&](const Quat& value) {
                Vec3 size{1, 1, 1};
                for (int i = 0; i < 3; ++i)
                    size[i] = std::abs(start[i]) > 1e-6f ? value[i] / start[i] : value[i];
                return size;
            };
            const auto away = [](const Vec3& size) { return std::max({std::abs(size[0] - 1), std::abs(size[1] - 1), std::abs(size[2] - 1)}); };
            for (const Quat& value : grows->values)
                if (const Vec3 size = change(value); away(size) > most) {
                    most = away(size);
                    motion.scale = size;
                }
            if (most > kStillScale) {
                motion.returns = motion.returns && away(change(grows->values.back())) < 0.005f;
                widen(motion, *grows, fps, isFirst, [](const Quat& a, const Quat& b) { return length(firstThree(a) - firstThree(b)) > kStillScale; });
            }
        }
        motions.push_back(std::move(motion));
    }
    return motions;
}

} // namespace viewer::anim
