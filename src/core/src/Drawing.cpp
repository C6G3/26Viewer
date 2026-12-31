// Vector drawings for other programs: as .svg, and as a picture.
//
// A shape is a list of triangles. Fills are fans over their outline: where they overlap they cancel out (even-odd), which
// leaves the holes and hollows. Outlines are strips: their overlaps add up. All triangles of a shape are filled as one, so
// that they meet without seams.

#include "viewer/core/Drawing.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace viewer::drawing {

namespace {

using Point = std::array<float, 2>;

/// Strip triangles alternate their winding: this makes each one count the same.
std::array<Point, 3> corners(const Drawing::Shape& shape, std::size_t at)
{
    std::array<Point, 3> t{shape.triangles[at], shape.triangles[at + 1], shape.triangles[at + 2]};
    const auto [a, b, c] = t;
    if (shape.outline && (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) < 0)
        std::swap(t[1], t[2]);
    return t;
}

std::string escaped(std::string_view text)
{
    std::string out;
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
        }
    }
    return out;
}

/// Up to four digits behind the point: "12.5", "0.0833".
std::string number(float value)
{
    std::string text = std::format("{:.4f}", value);
    text.erase(text.find_last_not_of('0') + 1);
    if (text.ends_with('.'))
        text.pop_back();
    return text == "-0" ? "0" : text;
}

struct Edge {
    double x0, y0, x1, y1; ///< y0 < y1
    int direction;
};

} // namespace

std::string toSvg(const Drawing& drawing)
{
    // Small drawings (0 to 1) are made larger, so that programs which round to pixels show them.
    const float scale = std::max(drawing.width, drawing.height) < 64 ? 1024 / std::max({drawing.width, drawing.height, 1e-6f}) : 1.0f;
    const std::string width = number(drawing.width * scale), height = number(drawing.height * scale);
    std::string out = std::format("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"{0}\" "
                                  "height=\"{1}\" viewBox=\"0 0 {0} {1}\">\n", width, height);
    for (const Drawing::Shape& shape : drawing.shapes) {
        if (shape.triangles.size() < 3)
            continue;
        const auto channel = [&](std::size_t c) { return static_cast<int>(std::lround(std::clamp(shape.color[c], 0.0f, 1.0f) * 255)); };
        out += std::format("<path fill=\"#{:02x}{:02x}{:02x}\"", channel(0), channel(1), channel(2));
        if (shape.color[3] < 0.999f)
            out += std::format(" fill-opacity=\"{}\"", number(std::max(shape.color[3], 0.0f)));
        out += std::format(" fill-rule=\"{}\" d=\"", shape.outline ? "nonzero" : "evenodd");
        for (std::size_t i = 0; i + 2 < shape.triangles.size(); i += 3) {
            const auto t = corners(shape, i);
            out += std::format("M{} {}L{} {}L{} {}Z", number(t[0][0] * scale), number(t[0][1] * scale), number(t[1][0] * scale),
                               number(t[1][1] * scale), number(t[2][0] * scale), number(t[2][1] * scale));
        }
        out += "\"><title>" + escaped(shape.name) + "</title></path>\n";
    }
    for (const Drawing::Label& label : drawing.labels)
        out += std::format("<text x=\"{}\" y=\"{}\" font-family=\"sans-serif\" font-size=\"{}\" text-anchor=\"middle\" fill=\"#8a8a8a\">{}</text>\n",
                           number((label.x + label.width / 2) * scale), number((label.y + 96) * scale), number(96 * scale), escaped(label.text));
    return out + "</svg>\n";
}

Image toImage(const Drawing& drawing, std::uint32_t pixels)
{
    constexpr int kLines = 5; // sampled per row of pixels; along a row the covered part is exact
    const double scale = pixels / std::max({static_cast<double>(drawing.width), static_cast<double>(drawing.height), 1e-9});
    Image image;
    image.width = std::max(1u, static_cast<std::uint32_t>(drawing.width * scale));
    image.height = std::max(1u, static_cast<std::uint32_t>(drawing.height * scale));
    image.format = "Vector drawing";
    image.rgba.assign(std::size_t{image.width} * image.height * 4, 0);
    std::vector<std::array<float, 4>> canvas(std::size_t{image.width} * image.height); // colours by how solid they are

    std::vector<Edge> edges;
    std::vector<double> covered;
    std::vector<std::pair<double, int>> crossings;
    for (const Drawing::Shape& shape : drawing.shapes) {
        edges.clear();
        double top = image.height, bottom = 0;
        for (std::size_t i = 0; i + 2 < shape.triangles.size(); i += 3) {
            const auto t = corners(shape, i);
            for (std::size_t k = 0; k < 3; ++k) {
                double x0 = t[k][0] * scale, y0 = t[k][1] * scale, x1 = t[(k + 1) % 3][0] * scale, y1 = t[(k + 1) % 3][1] * scale;
                if (y0 == y1 || !std::isfinite(x0 + y0 + x1 + y1))
                    continue;
                const int direction = y0 < y1 ? 1 : -1;
                if (direction < 0) {
                    std::swap(x0, x1);
                    std::swap(y0, y1);
                }
                edges.push_back({x0, y0, x1, y1, direction});
                top = std::min(top, y0);
                bottom = std::max(bottom, y1);
            }
        }
        std::ranges::sort(edges, {}, &Edge::y0);
        const float opacity = std::clamp(shape.color[3], 0.0f, 1.0f);
        const int first = std::max(0, static_cast<int>(std::floor(top)));
        const int last = std::min(static_cast<int>(image.height) - 1, static_cast<int>(std::floor(bottom)));
        std::size_t begin = 0;
        std::vector<std::size_t> active;
        for (int row = first; row <= last; ++row) {
            for (; begin < edges.size() && edges[begin].y0 < row + 1; ++begin)
                active.push_back(begin);
            std::erase_if(active, [&](std::size_t e) { return edges[e].y1 <= row; });
            if (active.empty())
                continue;
            covered.assign(image.width, 0.0);
            for (int line = 0; line < kLines; ++line) {
                const double y = row + (line + 0.5) / kLines;
                crossings.clear();
                for (const std::size_t e : active)
                    if (const Edge& edge = edges[e]; edge.y0 <= y && y < edge.y1)
                        crossings.emplace_back(edge.x0 + (edge.x1 - edge.x0) * (y - edge.y0) / (edge.y1 - edge.y0), edge.direction);
                std::ranges::sort(crossings);
                int turns = 0;
                for (std::size_t c = 0; c + 1 < crossings.size(); ++c) {
                    turns += shape.outline ? crossings[c].second : 1;
                    if (shape.outline ? turns == 0 : turns % 2 == 0)
                        continue;
                    const double from = std::clamp(crossings[c].first, 0.0, static_cast<double>(image.width));
                    const double to = std::clamp(crossings[c + 1].first, 0.0, static_cast<double>(image.width));
                    if (to <= from)
                        continue;
                    const auto left = static_cast<std::size_t>(from), right = std::min<std::size_t>(static_cast<std::size_t>(to), image.width - 1);
                    for (std::size_t x = left; x <= right; ++x)
                        covered[x] += std::max(0.0, std::min(to, x + 1.0) - std::max(from, static_cast<double>(x))) / kLines;
                }
            }
            for (std::uint32_t x = 0; x < image.width; ++x) {
                const float a = static_cast<float>(std::min(covered[x], 1.0)) * opacity;
                if (a <= 0)
                    continue;
                auto& pixel = canvas[std::size_t{static_cast<std::uint32_t>(row)} * image.width + x];
                for (std::size_t c = 0; c < 3; ++c)
                    pixel[c] = pixel[c] * (1 - a) + std::clamp(shape.color[c], 0.0f, 1.0f) * a;
                pixel[3] = pixel[3] * (1 - a) + a;
            }
        }
    }
    for (std::size_t i = 0; i < canvas.size(); ++i) {
        const auto& pixel = canvas[i];
        if (pixel[3] <= 0)
            continue;
        for (std::size_t c = 0; c < 3; ++c)
            image.rgba[4 * i + c] = static_cast<std::uint8_t>(std::lround(std::clamp(pixel[c] / pixel[3], 0.0f, 1.0f) * 255));
        image.rgba[4 * i + 3] = static_cast<std::uint8_t>(std::lround(std::clamp(pixel[3], 0.0f, 1.0f) * 255));
    }
    return image;
}

} // namespace viewer::drawing
