#include "ModelCanvas.hpp"

#include "../Application.hpp"
#include "BackgroundGraphics.hpp"

#include <QElapsedTimer>
#include <QMouseEvent>
#include <QPointer>
#include <QString>
#include <QVector2D>
#include <QWheelEvent>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

namespace viewer::app {

using mesh::AlphaUse;
using mesh::alphaUse;

namespace {

// GLSL 1.10 style (attribute/varying) so it runs on any desktop GL context,
// including the software renderer used on machines without drivers.
constexpr const char* kVertexShader = R"(
attribute vec3 position;
attribute vec3 normal;
attribute vec2 uv;
attribute vec2 uv2;
attribute float vertexAlpha;
attribute float openness;
uniform mat4 mvp;
uniform mat4 view;
uniform mat4 model;
uniform mat3 normalMatrix;
varying vec3 vNormal;
varying vec3 vPlace; // seen from the camera
varying vec2 vUv;
varying vec2 vUv2;
varying float vAlpha;
varying float vOpen;
void main() {
    vec4 place = model * vec4(position, 1.0);
    vNormal = normalMatrix * normal;
    vPlace = (view * place).xyz;
    vUv = uv;
    vUv2 = uv2;
    vAlpha = vertexAlpha;
    vOpen = openness;
    gl_Position = mvp * place;
}
)";

constexpr const char* kFragmentShader = R"(
#extension GL_ARB_shader_texture_lod : enable
uniform vec3 color;
uniform float lit;
uniform float alpha;
uniform float specular;  // highlight strength (glossy paint, chrome, glass)
uniform float shininess; // how tight the highlights are
uniform float rim;       // how much of the sky the surface reflects (paint, chrome, glass)
uniform vec3 up;         // the world's up, in view space (sky above, ground below)
uniform sampler2D tex;
uniform float textured;  // 1: colour from the part's texture
uniform float alphaTest; // texture alpha below this is cut out
uniform float texAlpha;  // 1: the texture's (and vertex's) alpha sets the coverage (glows, decals)
uniform float pane;      // 1: a car's window. Its texture lies over clear glass, as solid as its alpha says
// Blur's lightmapped surfaces, as its effects' "MaterialLOD" pass draws them
// (road_ln_ng.fxb): light = (lightmap.rgb * lightmap.a)^2, colour =
// sqrt(light * albedo * g_vLuminance). The lightmap is all the light they get.
// The game then tone-maps with automatic exposure; one fixed exposure stands
// in for g_vLuminance and that step here.
const float kLightmapExposure = 3.0;
varying vec3 vNormal;
uniform sampler2D lightmap;
uniform float lightmapped; // 1: the part's baked lighting (shadows) multiplies its colour
varying vec2 vUv;
varying vec2 vUv2;
varying float vAlpha;
varying vec3 vPlace;
varying float vOpen;

// With reflections the light comes from what is around the model (Environment), and shiny surfaces mirror that.
uniform float surrounded;    // 1: with reflections
uniform samplerCube around;  // for rough surfaces: each level is more blurred
uniform samplerCube clear;   // for smooth ones: each level is only smaller
uniform vec3 waves[9];       // the light on a matt surface, by where it faces: Environment::lightWaves
uniform mat3 toWorld;        // turns directions as the camera sees them back
uniform vec3 mirror;         // how much the surface mirrors seen straight on, at a flat angle, and how fast that changes
uniform float roughness;
uniform float metal;         // how much more it mirrors in its own colour, as metal does
uniform float lacquer;       // how much of a clear, smooth coat is over it
uniform float blurs;         // the last level for rough surfaces, if the smooth one is 0
uniform float fineness;      // how many values of the first clear level go to a direction's length

#ifdef GL_ARB_shader_texture_lod
// A car mirrors a whole street in a few hand's breadths, and in a bend all of it in a few pixels. So each pixel takes four places of
// its own, from the level that is about as fine as they are. What is made for rough surfaces is no help from further away: it is so
// blurred that nothing of the street would be left.
vec3 clearly(vec3 to) {
    vec3 right = dFdx(to), down = dFdy(to);
    float level = max(0.5 * log2(max(dot(right, right), dot(down, down)) * fineness * fineness + 1e-9) - 1.5, 0.0);
    vec3 one = 0.125 * right + 0.375 * down, other = 0.375 * right - 0.125 * down;
    return 0.25 * (textureCubeLod(clear, to + one, level).rgb + textureCubeLod(clear, to - one, level).rgb
                   + textureCubeLod(clear, to + other, level).rgb + textureCubeLod(clear, to - other, level).rgb);
}
vec3 blurred(vec3 to, float level) { return textureCubeLod(around, to, level).rgb; }
#else
vec3 clearly(vec3 to) { return textureCube(clear, to).rgb; }
vec3 blurred(vec3 to, float level) { return textureCube(around, to, level).rgb; }
#endif
vec3 mirrored(vec3 to, float rough) {
    float level = rough * blurs;
    vec3 light = level < 1.0 ? clearly(to) : vec3(0.0);
    return level > 0.0 ? mix(light, blurred(to, max(level - 1.0, 0.0)), min(level, 1.0)) : light;
}

vec3 daylight(vec3 n) {
    vec3 light = waves[0] + waves[1] * n.y + waves[2] * n.z + waves[3] * n.x + waves[4] * (n.x * n.y) + waves[5] * (n.y * n.z)
                 + waves[6] * (3.0 * n.z * n.z - 1.0) + waves[7] * (n.x * n.z) + waves[8] * (n.x * n.x - n.y * n.y);
    return max(light, vec3(0.0));
}

// Light brighter than white fades to white, instead of being cut off colour by colour.
vec3 onScreen(vec3 light) {
    float most = max(light.r, max(light.g, light.b));
    const float start = 0.76;
    if (most > start) {
        float less = 1.0 - (1.0 - start) * (1.0 - start) / (most + 1.0 - 2.0 * start);
        light = mix(vec3(less), light * (less / most), 1.0 / (0.15 * (most - less) + 1.0));
    }
    return pow(max(light, vec3(0.0)), vec3(1.0 / 2.2));
}

// `base` as it looks on the screen. The alpha that comes back is how much it covers; its light is in the colour already.
vec4 litBySurroundings(vec3 base, float covers) {
    vec3 v = normalize(-vPlace);
    vec3 n = normalize(vNormal);
    if (dot(n, v) < 0.0)
        n = -n; // (both faces are lit)
    float straight = clamp(dot(n, v), 0.0, 1.0);
    vec3 facing = toWorld * n;
    vec3 back = toWorld * reflect(-v, n);
    vec3 own = pow(base, vec3(2.2));
    // At its very edge a surface mirrors less, as in the game: the corners' directions are too coarse there.
    float reach = (0.1 + 0.9 * min(straight * 10.0, 1.0)) * vOpen;
    float share = mix(mirror.x, mirror.y, pow(1.0 - straight, mirror.z));
    float coat = lacquer * (0.055 + 0.6 * pow(1.0 - straight, 4.0));
    vec3 light = own * daylight(facing) * mix(0.3, 1.0, vOpen) * (1.0 - share) * (1.0 - metal) * covers;
    light += mirrored(back, roughness) * (vec3(share) + own * metal * (1.0 - share)) * reach;
    light = light * (1.0 - coat) + clearly(back) * (coat * reach);
    light = mix(own * covers, light, lit);
    return vec4(onScreen(light), covers + (1.0 - covers) * share * reach);
}

void main() {
    vec4 t = textured > 0.5 ? texture2D(tex, vUv) : vec4(1.0);
    t.a *= mix(1.0, vAlpha, texAlpha);
    if (t.a < alphaTest)
        discard;
    vec3 base = color * t.rgb;
    float covers = alpha * mix(1.0, t.a, texAlpha);
    if (pane > 0.5) {
        float solid = t.a * t.a; // (what is nearly clear has no colour to speak of)
        base = mix(color, t.rgb, solid);
        covers = min(alpha + solid, 1.0);
    }
    if (lightmapped > 0.5 && textured > 0.5) {
        vec4 l = texture2D(lightmap, vUv2);
        vec3 light = l.rgb * l.a;
        gl_FragColor = vec4(sqrt(max(light * light * base * kLightmapExposure, 0.0)), covers);
        return;
    }
    if (surrounded > 0.5) {
        gl_FragColor = litBySurroundings(base, covers);
        return;
    }
    // A studio around the model, like the game's lighting: a key light from the
    // upper front, a soft fill from the other side, light from the sky above and
    // the ground below, highlights, and the sky reflected at grazing angles.
    // Both faces are lit (models are often single-sided).
    vec3 n = normalize(vNormal);
    if (n.z < 0.0)
        n = -n;
    vec3 v = vec3(0.0, 0.0, 1.0);
    vec3 key = normalize(vec3(-0.45, 0.65, 0.62));
    vec3 fill = normalize(vec3(0.7, 0.05, 0.7));
    float sky = dot(n, up) * 0.5 + 0.5;
    vec3 ambient = mix(vec3(0.20, 0.19, 0.18), vec3(0.42, 0.45, 0.50), sky);
    vec3 diffuse = base * (ambient + vec3(0.78) * max(dot(n, key), 0.0) + vec3(0.22) * max(dot(n, fill), 0.0));
    float highlight = pow(max(dot(n, normalize(key + v)), 0.0), shininess) + 0.35 * pow(max(dot(n, normalize(fill + v)), 0.0), shininess);
    float fresnel = 0.04 + 0.96 * pow(1.0 - n.z, 5.0);
    vec3 r = reflect(-v, n);
    vec3 reflected = mix(vec3(0.16, 0.15, 0.14), vec3(0.75, 0.80, 0.88), smoothstep(-0.25, 0.35, dot(r, up)));
    vec3 shaded = diffuse + vec3(specular * highlight) + reflected * rim * fresnel;
    gl_FragColor = vec4(mix(base, shaded, lit), covers);
}
)";

/// How a part looks with "Materials" on, from the game's effect name.
struct Look {
    QVector3D color;
    float specular = 0.0f;
    float rim = 0.0f;
    float alpha = 1.0f;
    float lit = 1.0f; ///< 1: shaded by the light; lower: glows (lights)
    bool known = false;
    float shininess = 24.0f; ///< Tight (chrome, glass) to broad (rubber) highlights.
};

/// The look of a material that says in numbers how it takes the light.
Look lookFor(const Mesh::Part::Surface& surface, const QVector3D& color)
{
    const float smooth = 1.0f - surface.roughness;
    const float shine = smooth * smooth;
    Look look{color, 0.05f + 0.75f * shine, 0.05f + (surface.metallic > 0.5f ? 0.8f : 0.5f) * shine};
    look.alpha = surface.opacity;
    look.lit = 1.0f - surface.glow;
    look.shininess = 8.0f + 150.0f * shine;
    look.known = true;
    return look;
}

Look lookFor(const std::string& shader, const QVector3D& paint)
{
    std::string s = shader;
    for (char& c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto has = [&](const char* what) { return s.find(what) != std::string::npos; };
    if (has("_paint")) // glossy clear coat over the colour
        return {paint, 0.6f, 0.55f, 1.0f, 1.0f, true, 90.0f};
    if (has("_glass") || has("_vehglass"))
        return {QVector3D(0.06f, 0.08f, 0.10f), 1.0f, 0.9f, 0.35f, 1.0f, true, 160.0f};
    if (has("_light"))
        return {QVector3D(1.0f, 0.96f, 0.88f), 0.3f, 0.2f, 1.0f, 0.35f, true, 60.0f};
    if (has("_neon"))
        return {QVector3D(0.85f, 0.9f, 1.0f), 0.2f, 0.0f, 1.0f, 0.3f, true, 20.0f};
    if (has("_alloy") || has("_chrome"))
        return {QVector3D(0.72f, 0.73f, 0.76f), 0.9f, 0.85f, 1.0f, 1.0f, true, 120.0f};
    if (has("_matt")) // rubber, plastic trim
        return {QVector3D(0.16f, 0.16f, 0.17f), 0.06f, 0.05f, 1.0f, 1.0f, true, 8.0f};
    if (has("veh_default"))
        return {QVector3D(0.30f, 0.31f, 0.33f), 0.15f, 0.12f, 1.0f, 1.0f, true, 30.0f};
    return {};
}

/// The windows and lamp covers of cars.
bool isCarGlass(const Mesh::Part& part)
{
    const QString effect = QString::fromStdString(part.shader);
    return effect.startsWith(QLatin1String("veh_glass"), Qt::CaseInsensitive) || effect.startsWith(QLatin1String("vehicle_vehglass"), Qt::CaseInsensitive);
}

/// An effect's tint: its "g_vColour" (rgb times strength in the 4th value), or white.
/// Negative colours darken what's behind instead of lighting it.
QVector3D effectTint(const Mesh::Part& part)
{
    for (const Mesh::Constant& c : part.constants)
        if (c.name == "g_vColour" && c.values.size() >= 4)
            return QVector3D(c.values[0], c.values[1], c.values[2]) * c.values[3];
    return {1, 1, 1};
}

QVector3D rgb(const QColor& c)
{
    return {static_cast<float>(c.redF()), static_cast<float>(c.greenF()), static_cast<float>(c.blueF())};
}

/// Squashes the model flat onto the ground (y = h) along a light from above:
/// the ground shadow.
QMatrix4x4 shadowMatrix(float h)
{
    const QVector3D light(0.55f, -1.0f, 0.35f); // direction the light travels
    const float sx = light.x() / light.y();
    const float sz = light.z() / light.y();
    return QMatrix4x4(1, -sx, 0, sx * h, //
                      0, 0, 0, h,        //
                      0, -sz, 1, sz * h, //
                      0, 0, 0, 1);
}


QVector3D ownColor(std::uint32_t c)
{
    return QVector3D(static_cast<float>((c >> 16) & 0xFF), static_cast<float>((c >> 8) & 0xFF), static_cast<float>(c & 0xFF)) / 255.0f;
}

constexpr int kStride = kVertexFloats * sizeof(float);
constexpr float kFieldOfView = 45; ///< Degrees, from bottom to top.

/// What is in the picture. Of a track that is a small part, most of the time: everything else needn't be drawn.
class Seen {
public:
    Seen(float aspect, float nearest, float height) : m_nearest(nearest)
    {
        const float up = std::tan(qDegreesToRadians(kFieldOfView / 2)), across = up * aspect;
        m_up = QVector2D(1, up).normalized();
        m_across = QVector2D(1, across).normalized();
        m_dots = height / up;
    }
    /// Something round, as seen from the camera (which looks along -z). Not what is smaller than a dot.
    [[nodiscard]] bool contains(const QVector3D& middle, float radius) const
    {
        if (middle.z() - radius > -m_nearest || std::abs(middle.y()) * m_up.x() + middle.z() * m_up.y() > radius
            || std::abs(middle.x()) * m_across.x() + middle.z() * m_across.y() > radius)
            return false;
        return radius * m_dots > -middle.z() * 0.7f;
    }

private:
    float m_nearest;
    float m_dots;                ///< What is a unit wide has that many dots, a unit away.
    QVector2D m_up, m_across;    ///< The directions that lead out of the picture.
};

/// For a job in the background: it goes on until it's told to stop, after the windows, and doesn't ask more of the graphics card than that
/// does in a moment.
GoOn until(std::shared_ptr<const std::atomic<bool>> stop)
{
    QElapsedTimer sinceMark;
    sinceMark.start();
    return [stop = std::move(stop), sinceMark]() mutable {
        if (sinceMark.elapsed() > 5) {
            CardMark::here().wait();
            sinceMark.start();
        }
        Application::letWindowsGoFirst();
        return !*stop;
    };
}
/// For one that is so short that it is done here and now.
bool atOnce()
{
    return true;
}

} // namespace

// ---- PartSettings ------------------------------------------------------------------------

void PartSettings::find(QOpenGLShaderProgram& program)
{
    static constexpr std::array<const char*, kCount> kNames{"color", "lit", "alpha", "specular", "shininess", "rim", "textured", "alphaTest",
                                                            "texAlpha", "pane", "lightmapped", "surrounded", "mirror", "roughness", "metal", "lacquer"};
    m_program = &program;
    m_settings.fill({});
    for (std::size_t i = 0; i < kCount; ++i)
        m_settings[i].place = program.uniformLocation(kNames[i]);
}

void PartSettings::set(Name name, float value)
{
    Setting& setting = m_settings[name];
    if (setting.isSent && setting.value.x() == value)
        return;
    setting.value.setX(value);
    setting.isSent = true;
    m_program->setUniformValue(setting.place, value);
}

void PartSettings::set(Name name, const QVector3D& value)
{
    Setting& setting = m_settings[name];
    if (setting.isSent && setting.value.x() == value.x() && setting.value.y() == value.y() && setting.value.z() == value.z())
        return;
    setting.value = value;
    setting.isSent = true;
    m_program->setUniformValue(setting.place, value);
}

// ---- ModelCanvas -------------------------------------------------------------------------

struct ModelCanvas::PartLook {
    Look look;
    mesh::Shine shine;
    QVector3D color;                 ///< Its own, or what its texture is mixed with.
    GLuint texture = 0;              ///< 0: it has only the colour.
    GLuint light = 0;                ///< Its baked lighting, or 0.
    AlphaUse use = AlphaUse::Opaque; ///< Of the texture's alpha.
    bool isOverlay = false;          ///< A model's collision: see-through over the model, and outlined.
    bool isGlass = false;            ///< A car's window or lamp cover.
    bool isPane = false;             ///< One with a picture on it.
    bool darkens = false;            ///< A glow that takes light away.
};

ModelCanvas::ModelCanvas(QWidget* parent) : QOpenGLWidget(parent)
{
    BackgroundGraphics::endWarmUp();
    setMinimumSize(200, 150);
    setFocusPolicy(Qt::ClickFocus);
    setCursor(Qt::OpenHandCursor);
    setToolTip(tr("Drag to orbit · right-drag to pan · wheel to zoom · double-click to reset"));
    QSurfaceFormat f = format();
    f.setDepthBufferSize(24);
    f.setStencilBufferSize(8); // the ground shadow darkens each pixel once
    f.setSamples(4);           // smooth wireframe and grid lines
    setFormat(f);
}

ModelCanvas::~ModelCanvas()
{
    letGo();
    makeCurrent();
    for (const GLuint texture : {m_aroundTexture, m_clearTexture})
        if (texture)
            glDeleteTextures(1, &texture);
    m_gridLines.destroy();
    doneCurrent();
}

void ModelCanvas::setMesh(std::shared_ptr<const Mesh> mesh, std::shared_ptr<const ModelOutline> outline, bool keepView)
{
    letGo();
    m_mesh = std::move(mesh);
    m_outline = !m_mesh ? nullptr : outline ? std::move(outline) : ModelOutline::of(*m_mesh);
    m_state = m_mesh && !m_mesh->indices.empty() ? State::Waiting : State::Nothing;
    m_stop = std::make_shared<std::atomic<bool>>(false);
    m_lod = 0;
    m_mirror = m_mesh && m_mesh->leftHanded;
    m_visible.assign(m_mesh ? m_mesh->parts.size() : 0, true);
    m_highlighted.assign(m_visible.size(), false);
    if (m_mesh && m_mesh->vertexCount()) { // the box around it → camera framing, grid and ground
        const QVector3D& low = m_outline->low;
        const QVector3D& high = m_outline->high;
        m_center = (low + high) * 0.5f;
        m_radius = std::max(0.001f, (high - low).length() * 0.5f);
        m_ground = low.y();
        buildGrid(low, high);
    }
    if (!keepView)
        resetView();
    emit workChanged();
    update();
}

void ModelCanvas::buildGrid(const QVector3D& lo, const QVector3D& hi)
{
    // A "nice" spacing (…, 0.1, 1, 10, …) with every 5th line stronger.
    const float spacing = std::pow(10.0f, std::floor(std::log10(std::max(m_radius / 2.0f, 1e-4f))));
    const float margin = m_radius * 0.6f;
    const auto from = [&](float v) { return std::floor((v - margin) / spacing); };
    const auto to = [&](float v) { return std::ceil((v + margin) / spacing); };
    const int x0 = static_cast<int>(from(lo.x())), x1 = static_cast<int>(to(hi.x()));
    const int z0 = static_cast<int>(from(lo.z())), z1 = static_cast<int>(to(hi.z()));
    std::vector<float> minor, major;
    const auto line = [](std::vector<float>& out, float ax, float az, float bx, float bz, float y) {
        // as in fillVertices(): position, normal (up), uv, lightmap uv, alpha, openness
        const std::array<float, kVertexFloats> a{ax, y, az, 0, 1, 0, 0, 0, 0, 0, 1, 1};
        const std::array<float, kVertexFloats> b{bx, y, bz, 0, 1, 0, 0, 0, 0, 0, 1, 1};
        out.insert(out.end(), a.begin(), a.end());
        out.insert(out.end(), b.begin(), b.end());
    };
    for (int i = x0; i <= x1; ++i)
        line(i % 5 ? minor : major, i * spacing, z0 * spacing, i * spacing, z1 * spacing, m_ground);
    for (int k = z0; k <= z1; ++k)
        line(k % 5 ? minor : major, x0 * spacing, k * spacing, x1 * spacing, k * spacing, m_ground);
    m_gridMinorPoints = static_cast<int>(minor.size() / kVertexFloats);
    m_gridMajorPoints = static_cast<int>(major.size() / kVertexFloats);
    m_gridData = std::move(minor);
    m_gridData.insert(m_gridData.end(), major.begin(), major.end());
    m_gridDirty = true;
}

void ModelCanvas::setLod(int lod)
{
    m_lod = std::max(0, lod);
    update();
}

void ModelCanvas::setVisibleParts(std::vector<bool> visible)
{
    m_visible = std::move(visible);
    update();
}

void ModelCanvas::setHighlightedParts(std::vector<int> parts)
{
    m_highlighted.assign(m_visible.size(), false);
    for (int p : parts)
        if (p >= 0 && static_cast<std::size_t>(p) < m_highlighted.size())
            m_highlighted[static_cast<std::size_t>(p)] = true;
    update();
}

void ModelCanvas::setShowSolid(bool on)
{
    m_solid = on;
    update();
}

void ModelCanvas::setShowWireframe(bool on)
{
    m_wireframe = on;
    update();
}

void ModelCanvas::setShowGrid(bool on)
{
    m_grid = on;
    update();
}

void ModelCanvas::setShowShadow(bool on)
{
    m_shadow = on;
    update();
}

void ModelCanvas::setShowMaterials(bool on)
{
    m_materials = on;
    m_looks.clear();
    update();
}

void ModelCanvas::setPaintColor(const QColor& color)
{
    m_paint = rgb(color);
    m_looks.clear();
    update();
}

void ModelCanvas::setShowReflections(bool on)
{
    m_reflections = on;
    update();
}

void ModelCanvas::setSurroundings(std::shared_ptr<const Environment> surroundings)
{
    m_surroundings = std::move(surroundings);
    m_surroundingsDirty = true;
    update();
}

void ModelCanvas::resetView()
{
    m_target = m_center;
    m_distance = m_radius * 2.6f;
    m_yaw = -35.0f;
    m_pitch = 20.0f;
    update();
}

void ModelCanvas::setCamera(float yaw, float pitch, float zoom, std::optional<QVector3D> target)
{
    m_yaw = yaw;
    m_pitch = std::clamp(pitch, -89.0f, 89.0f);
    m_distance = m_radius * 2.6f / std::max(zoom, 0.001f);
    if (target)
        m_target = *target;
    update();
}

bool ModelCanvas::partVisible(std::size_t part) const
{
    return part < m_visible.size() && m_visible[part];
}

void ModelCanvas::initializeGL()
{
    initializeOpenGLFunctions();
    m_program.addShaderFromSourceCode(QOpenGLShader::Vertex, kVertexShader);
    m_program.addShaderFromSourceCode(QOpenGLShader::Fragment, kFragmentShader);
    m_program.bindAttributeLocation("position", 0);
    m_program.bindAttributeLocation("normal", 1);
    m_program.bindAttributeLocation("uv", 2);
    m_program.bindAttributeLocation("vertexAlpha", 3);
    m_program.bindAttributeLocation("uv2", 4);
    m_program.bindAttributeLocation("openness", 5);
    m_glReady = m_program.link();
    m_settings.find(m_program);
    m_gridLines.create();
    m_gridDirty = true;
    if (m_state != State::Nothing)
        m_state = State::Waiting;
}

// ---- A model on its way to the graphics card ---------------------------------------------

ModelCanvas::Work ModelCanvas::work() const
{
    if (!isVisible() || !m_glReady)
        return Work::None;
    if (m_state == State::Waiting || m_state == State::Coming)
        return Work::Model;
    return m_edgesComing ? Work::Edges : Work::None;
}

void ModelCanvas::sayWorkChanged()
{
    QMetaObject::invokeMethod(this, &ModelCanvas::workChanged, Qt::QueuedConnection); // (not while it draws)
}

void ModelCanvas::showEvent(QShowEvent* event)
{
    QOpenGLWidget::showEvent(event);
    sayWorkChanged();
}

void ModelCanvas::hideEvent(QHideEvent* event)
{
    QOpenGLWidget::hideEvent(event);
    sayWorkChanged();
}

void ModelCanvas::take(ModelOnCard brought)
{
    m_onCard = std::move(brought);
    m_state = State::There;
    m_looks.clear();
    m_poseDirty = !m_boneMatrices.empty();
    sayWorkChanged();
}

void ModelCanvas::bringInBackground()
{
    if (m_state != State::Coming)
        return; // it's another model by now
    if (!m_background) {
        doneCurrent();
        m_background = BackgroundGraphics::beside(*context());
    }
    const auto bringHere = [this] {
        makeCurrent();
        take(ModelOnCard::bring(*this, *m_mesh, *m_outline, atOnce));
        doneCurrent();
        update();
    };
    if (!m_background) {
        bringHere();
        return;
    }
    struct Brought {
        ModelOnCard model;
        bool isDone = false;
    };
    const auto brought = std::make_shared<Brought>();
    m_background->run(
        [mesh = m_mesh, outline = m_outline, stop = m_stop, brought](QOpenGLFunctions* gl) {
            if (!gl || *stop)
                return;
            brought->model = ModelOnCard::bring(*gl, *mesh, *outline, until(stop));
            brought->isDone = true;
        },
        [guard = QPointer(this), stop = m_stop, brought, background = m_background, bringHere] {
            ModelCanvas* canvas = guard;
            if (*stop) { // (the canvas is gone or shows something else)
                if (brought->isDone)
                    background->run([brought, stop](QOpenGLFunctions* gl) {
                        if (gl)
                            brought->model.free(*gl, until(stop));
                    });
            } else if (canvas && brought->isDone) {
                canvas->take(std::move(brought->model));
                canvas->update();
            } else if (canvas) {
                bringHere();
            }
        });
}

void ModelCanvas::letGo()
{
    if (m_stop)
        *m_stop = true;
    m_state = State::Nothing;
    m_rest.clear();
    m_rest.shrink_to_fit();
    m_edgeLod = -1;
    m_edgesComing = false;
    ++m_edgesAsked;
    if (m_onCard.vertices.empty() && m_edges.lines.empty())
        return;
    makeCurrent();
    // Nothing here may use it any more, or it would only go with this context, while the window waits.
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    for (GLuint place = 0; place < 6; ++place)
        glVertexAttribPointer(place, 1, GL_FLOAT, GL_FALSE, 0, nullptr);
    for (const GLenum unit : {GL_TEXTURE1, GL_TEXTURE0}) {
        glActiveTexture(unit);
        glBindTexture(GL_TEXTURE_2D, 0);
    }
    if (!m_background) {
        m_onCard.free(*this, atOnce);
        m_edges.free(*this, atOnce);
        doneCurrent();
        return;
    }
    const CardMark lastPicture = CardMark::here();
    doneCurrent();
    m_background->run([lastPicture, model = std::make_shared<ModelOnCard>(std::exchange(m_onCard, {})), edges = std::make_shared<EdgesOnCard>(std::exchange(m_edges, {})),
                       goOn = until(m_stop)](QOpenGLFunctions* gl) {
        if (!gl)
            return;
        lastPicture.wait();
        model->free(*gl, goOn);
        edges->free(*gl, goOn);
    });
}

bool ModelCanvas::haveEdges(bool ofAll)
{
    if (m_edgeLod == m_lod && (m_edgesOfAll || !ofAll))
        return !m_edgesComing;
    m_edgeLod = m_lod;
    m_edgesOfAll = ofAll;
    ++m_edgesAsked;
    if (m_background) {
        m_edgesComing = true;
        QMetaObject::invokeMethod(this, &ModelCanvas::bringEdgesInBackground, Qt::QueuedConnection);
        return false;
    }
    m_edges.free(*this, atOnce);
    m_edges = EdgesOnCard::bring(*this, *m_mesh, *m_outline, m_lod, ofAll, atOnce);
    return true;
}

void ModelCanvas::bringEdgesInBackground()
{
    if (!m_edgesComing)
        return;
    emit workChanged();
    const auto brought = std::make_shared<EdgesOnCard>();
    m_background->run(
        [mesh = m_mesh, outline = m_outline, stop = m_stop, lod = m_edgeLod, ofAll = m_edgesOfAll, brought](QOpenGLFunctions* gl) {
            if (gl && !*stop)
                *brought = EdgesOnCard::bring(*gl, *mesh, *outline, lod, ofAll, until(stop));
        },
        [guard = QPointer(this), stop = m_stop, asked = m_edgesAsked, brought, background = m_background] {
            ModelCanvas* canvas = guard;
            if (canvas && !*stop && canvas->m_edgesAsked == asked) {
                std::swap(canvas->m_edges, *brought);
                canvas->m_edgesComing = false;
                emit canvas->workChanged();
                canvas->update();
            }
            background->run([gone = brought, stop](QOpenGLFunctions* gl) { // those from before, or these when nobody wants them any more
                if (gl)
                    gone->free(*gl, until(stop));
            });
        });
}

void ModelCanvas::setSkinning(std::vector<Influence> influences)
{
    m_influences = std::move(influences);
}

void ModelCanvas::setBoneMatrices(std::vector<Matrix43> matrices)
{
    if (matrices.empty() && m_boneMatrices.empty())
        return; // at rest already
    m_boneMatrices = std::move(matrices);
    m_poseDirty = true;
    update();
}

void ModelCanvas::applyPose()
{
    m_poseDirty = false;
    if (m_rest.empty()) {
        m_rest.resize(m_mesh->vertexCount() * kVertexFloats);
        fillVertices(*m_mesh, *m_outline, 0, m_mesh->vertexCount(), m_rest.data());
    }
    std::vector<float> posed = m_rest;
    const std::size_t count = m_boneMatrices.empty() ? 0 : std::min(m_influences.size(), m_mesh->vertexCount());
    for (std::size_t v = 0; v < count; ++v) {
        const Influence& in = m_influences[v];
        if (in.bone[0] < 0)
            continue;
        float* out = &posed[kVertexFloats * v];
        const std::array<float, 3> p{out[0], out[1], out[2]}, n{out[3], out[4], out[5]};
        std::array<float, 3> sp{}, sn{};
        float total = 0;
        for (std::size_t k = 0; k < 4; ++k) {
            const int b = in.bone[k];
            if (b < 0 || static_cast<std::size_t>(b) >= m_boneMatrices.size() || in.weight[k] <= 0)
                continue;
            const auto q = anim::apply(m_boneMatrices[static_cast<std::size_t>(b)], p);
            const auto r = anim::rotate(m_boneMatrices[static_cast<std::size_t>(b)], n);
            for (std::size_t c = 0; c < 3; ++c) {
                sp[c] += q[c] * in.weight[k];
                sn[c] += r[c] * in.weight[k];
            }
            total += in.weight[k];
        }
        if (total <= 0)
            continue;
        const float len = std::sqrt(sn[0] * sn[0] + sn[1] * sn[1] + sn[2] * sn[2]);
        for (std::size_t c = 0; c < 3; ++c) {
            out[c] = sp[c] / total;
            out[3 + c] = len > 0 ? sn[c] / len : n[c];
        }
    }
    for (std::size_t i = 0; i < m_onCard.vertices.size(); ++i) {
        const ModelOutline::Piece& piece = m_outline->pieces[i];
        glBindBuffer(GL_ARRAY_BUFFER, m_onCard.vertices[i]);
        glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<qopengl_GLsizeiptr>(piece.vertexCount * kStride), posed.data() + piece.firstVertex * kVertexFloats);
    }
}

void ModelCanvas::uploadSurroundings()
{
    m_surroundingsDirty = false;
    m_surroundingsReady = false;
    if (!m_surroundings)
        return;
    for (int i = 0; i < 8 && glGetError() != GL_NO_ERROR; ++i) {
    }
    // `sideOf` says what is in a side. The first level of the one for rough surfaces isn't needed: it is as clear as the other.
    const auto send = [&](GLenum unit, GLuint& texture, std::size_t first, const auto& sideOf) {
        if (!texture)
            glGenTextures(1, &texture);
        glActiveTexture(unit);
        glBindTexture(GL_TEXTURE_CUBE_MAP, texture);
        for (std::size_t level = first; level < Environment::kLevels; ++level)
            for (std::size_t side = 0; side < Environment::kSides; ++side) {
                const auto width = static_cast<GLsizei>(Environment::widthOf(level));
                glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + static_cast<GLenum>(side), static_cast<GLint>(level - first), GL_RGB16F, width, width, 0,
                             GL_RGB, GL_FLOAT, sideOf(level, side).data());
            }
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, static_cast<GLint>(Environment::kLevels - first) - 1);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    };
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    send(GL_TEXTURE2, m_aroundTexture, 1, [&](std::size_t level, std::size_t side) { return m_surroundings->side(level, side); });
    send(GL_TEXTURE3, m_clearTexture, 0, [&](std::size_t level, std::size_t side) { return m_surroundings->clearSide(level, side); });
    m_surroundingsReady = glGetError() == GL_NO_ERROR; // (a very old driver has no such textures: no reflections then)
    if (context()->hasExtension(QByteArrayLiteral("GL_ARB_seamless_cube_map")) || context()->format().version() >= std::pair(3, 2))
        glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS); // the sides' edges don't show
    glActiveTexture(GL_TEXTURE0);
}

QMatrix4x4 ModelCanvas::viewMatrix() const
{
    QMatrix4x4 view;
    view.translate(0, 0, -m_distance);
    view.rotate(m_pitch, 1, 0, 0);
    view.rotate(m_yaw, 0, 1, 0);
    if (m_mirror)
        view.scale(-1.0f, 1.0f, 1.0f);
    view.translate(-m_target);
    return view;
}

// ---- The picture -------------------------------------------------------------------------

void ModelCanvas::describeVertices()
{
    m_program.setAttributeBuffer(0, GL_FLOAT, 0, 3, kStride);
    m_program.setAttributeBuffer(1, GL_FLOAT, 3 * sizeof(float), 3, kStride);
    m_program.setAttributeBuffer(2, GL_FLOAT, 6 * sizeof(float), 2, kStride);
    m_program.setAttributeBuffer(4, GL_FLOAT, 8 * sizeof(float), 2, kStride);
    m_program.setAttributeBuffer(3, GL_FLOAT, 10 * sizeof(float), 1, kStride);
    m_program.setAttributeBuffer(5, GL_FLOAT, 11 * sizeof(float), 1, kStride);
}

ModelCanvas::PartLook ModelCanvas::lookOf(std::size_t p, bool dark) const
{
    const Mesh::Part& part = m_mesh->parts[p];
    const QVector3D base = dark ? QVector3D(0.78f, 0.80f, 0.84f) : QVector3D(0.70f, 0.72f, 0.76f);
    const QVector3D hull(0.62f, 0.45f, 0.78f); // shadow hulls, when shown
    PartLook out;
    out.isOverlay = part.collision && m_outline->isHelper[p];
    out.isGlass = isCarGlass(part);
    out.shine = mesh::shineOf(part);

    Look& look = out.look;
    if (m_materials && !part.shadow && !part.collision)
        look = part.surface ? lookFor(*part.surface, part.color ? ownColor(part.color) : base) : lookFor(part.shader, m_paint);
    if (look.known && !part.surface && part.mirror && part.mirror->straight > 0.5f && part.color && (part.color & 0xE0E0E0) == 0)
        look = lookFor("_chrome", m_paint); // a black mirror
    else if (look.known && !part.surface && part.color)
        look.color = ownColor(part.color);
    if (!look.known)
        look.color = part.shadow ? hull : part.color ? ownColor(part.color) : base;
    if (m_materials && part.tint == Mesh::Part::Tint::Paint)
        look.color = m_paint;
    if (out.isOverlay)
        look.alpha = 0.3f;
    out.color = look.color;

    // With materials on, a part with a colour texture shows it (lit like the rest).
    const auto onCard = [this](int texture) {
        return m_materials && texture >= 0 && static_cast<std::size_t>(texture) < m_onCard.textures.size();
    };
    const int texture = m_outline->colour[p];
    if (!onCard(texture))
        return out;
    const AlphaUse use = alphaUse(part, m_onCard.seeThrough[static_cast<std::size_t>(texture)]);
    if (use == AlphaUse::Blend || use == AlphaUse::Glow)
        look.alpha = std::min(look.alpha, 0.999f); // drawn after the solid parts
    out.texture = out.isOverlay ? 0 : m_onCard.textures[static_cast<std::size_t>(texture)];
    if (!out.texture)
        return out;
    if (const int light = m_outline->light[p]; onCard(light))
        out.light = m_onCard.textures[static_cast<std::size_t>(light)];
    out.isPane = out.isGlass;
    if (out.isPane)
        return out;
    out.use = use;
    if (use == AlphaUse::Glow) {
        out.color = effectTint(part);
        out.darkens = out.color.x() < 0 && out.color.y() <= 0 && out.color.z() <= 0;
        if (out.darkens)
            out.color = -out.color;
    } else {
        out.color = part.tint == Mesh::Part::Tint::Paint ? m_paint : part.tint == Mesh::Part::Tint::Fixed ? ownColor(part.color) : QVector3D(1, 1, 1);
    }
    return out;
}

void ModelCanvas::paintGL()
{
    using S = PartSettings;
    const QColor background = palette().color(QPalette::Window);
    glClearColor(static_cast<float>(background.redF()), static_cast<float>(background.greenF()),
                 static_cast<float>(background.blueF()), 1.0f);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    if (!m_glReady)
        return;
    if (m_state == State::Waiting) {
        if (ModelOnCard::isLarge(*m_mesh)) {
            m_state = State::Coming;
            QMetaObject::invokeMethod(this, &ModelCanvas::bringInBackground, Qt::QueuedConnection);
        } else {
            take(ModelOnCard::bring(*this, *m_mesh, *m_outline, atOnce));
        }
    }
    if (m_state != State::There)
        return;
    if (m_poseDirty)
        applyPose();
    const bool reflections = m_reflections && m_materials;
    if (reflections && m_surroundingsDirty)
        uploadSurroundings();
    const Mesh& mesh = *m_mesh;
    const bool dark = background.lightnessF() < 0.5;
    if (m_looks.empty() || m_looksAreDark != dark) {
        m_looksAreDark = dark;
        m_looks.clear();
        m_looks.reserve(mesh.parts.size());
        for (std::size_t p = 0; p < mesh.parts.size(); ++p)
            m_looks.push_back(lookOf(p, dark));
    }

    glEnable(GL_DEPTH_TEST);
    // Near/far planes from the model size keep depth precision good for tiny and huge models.
    const float aspect = static_cast<float>(width()) / static_cast<float>(std::max(1, height()));
    const float nearest = std::max(m_distance - m_radius * 4.0f, std::min(m_radius * 0.01f, m_distance * 0.05f));
    QMatrix4x4 projection;
    projection.perspective(kFieldOfView, aspect, nearest, m_distance + m_radius * 4.0f);
    const QMatrix4x4 view = viewMatrix();
    const auto isInPicture = [&, isPosed = !m_boneMatrices.empty(), seen = Seen(aspect, nearest, static_cast<float>(height() * devicePixelRatio()))](
                                 const QMatrix4x4& toView, std::size_t part, float grows) {
        const ModelOutline::Ball& ball = m_outline->balls[part];
        return isPosed || seen.contains(toView.map(ball.middle), ball.radius * grows);
    };
    m_program.bind();
    m_program.setUniformValue("mvp", projection * view);
    m_program.setUniformValue("model", QMatrix4x4());
    m_program.setUniformValue("view", view);
    m_program.setUniformValue("normalMatrix", view.normalMatrix());
    m_program.setUniformValue("around", 2); // (also without reflections: two kinds of textures can't share a unit)
    m_program.setUniformValue("clear", 3);
    if (reflections && m_surroundingsReady) {
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_CUBE_MAP, m_aroundTexture);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_CUBE_MAP, m_clearTexture);
        glActiveTexture(GL_TEXTURE0);
        QMatrix4x4 turn;
        turn.rotate(m_pitch, 1, 0, 0);
        turn.rotate(m_yaw, 0, 1, 0);
        m_program.setUniformValue("toWorld", turn.transposed().toGenericMatrix<3, 3>());
        m_program.setUniformValueArray("waves", m_surroundings->lightWaves().front().data(), 9, 3);
        m_program.setUniformValue("blurs", static_cast<float>(Environment::kLevels - 1));
        m_program.setUniformValue("fineness", static_cast<float>(Environment::kWidth) / 2);
    }
    m_program.setUniformValue("up", view.mapVector(QVector3D(0, 1, 0)).normalized());
    m_program.setUniformValue("tex", 0);
    m_program.setUniformValue("lightmap", 1);
    const auto setPlain = [this] { // nothing but its colour
        for (const S::Name name : {S::Surrounded, S::Specular, S::Rim, S::Textured, S::AlphaTest, S::TexAlpha, S::Pane, S::Lit})
            m_settings.set(name, 0.0f);
        m_settings.set(S::Alpha, 1.0f);
    };
    setPlain();
    for (int place = 0; place < 6; ++place)
        m_program.enableAttributeArray(place);

    /// What is drawn of a part at this level of detail: a run among the indices of its piece. Null: nothing.
    const auto runOf = [&](std::size_t part) -> const Mesh::Range* {
        const auto& lods = m_outline->places[part].lods;
        return static_cast<std::size_t>(m_lod) < lods.size() && lods[m_lod].indexCount ? &lods[m_lod] : nullptr;
    };
    constexpr std::size_t kNone = ~std::size_t{0};
    std::size_t current = kNone; // the piece whose buffers are bound
    const auto usePieceOf = [&](std::size_t part, const std::vector<GLuint>& indices) {
        const std::size_t piece = m_outline->places[part].piece;
        if (std::exchange(current, piece) == piece)
            return;
        glBindBuffer(GL_ARRAY_BUFFER, m_onCard.vertices[piece]);
        describeVertices();
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices[piece]);
    };
    const auto draw = [&](GLenum kind, std::size_t first, std::size_t count) {
        glDrawElements(kind, static_cast<GLsizei>(count), GL_UNSIGNED_INT, reinterpret_cast<const void*>(first * sizeof(std::uint32_t)));
    };

    // Ground grid
    if (std::exchange(m_gridDirty, false)) {
        m_gridLines.bind();
        m_gridLines.allocate(m_gridData.data(), static_cast<int>(m_gridData.size() * sizeof(float)));
    }
    if (m_grid && (m_gridMinorPoints || m_gridMajorPoints)) {
        const QVector3D text = rgb(palette().color(QPalette::Text));
        const QVector3D back = rgb(background);
        glDepthMask(GL_FALSE); // the model covers it, also where it lies on the ground (a road)
        m_gridLines.bind();
        describeVertices();
        m_settings.set(S::Color, back + (text - back) * 0.13f);
        glDrawArrays(GL_LINES, 0, m_gridMinorPoints);
        m_settings.set(S::Color, back + (text - back) * 0.3f);
        glDrawArrays(GL_LINES, m_gridMinorPoints, m_gridMajorPoints);
        glDepthMask(GL_TRUE);
    }

    // Ground shadow: the visible parts squashed onto the ground, each pixel darkened once.
    if (m_shadow) {
        const QMatrix4x4 flat = shadowMatrix(m_ground + m_radius * 0.002f), flatInView = view * flat;
        m_program.setUniformValue("model", flat);
        m_settings.set(S::Color, QVector3D(0, 0, 0));
        m_settings.set(S::Alpha, dark ? 0.7f : 0.3f);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE); // keep the picture opaque
        glDepthMask(GL_FALSE);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_EQUAL, 0, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
        Mesh::Range run; // parts that follow each other are drawn in one go
        for (std::size_t p = 0; p < mesh.parts.size(); ++p) {
            const Mesh::Range* next = partVisible(p) && !m_outline->isHelper[p] && isInPicture(flatInView, p, 1.2f) ? runOf(p) : nullptr;
            if (!next)
                continue;
            if (m_outline->places[p].piece == current && run.firstIndex + run.indexCount == next->firstIndex) {
                run.indexCount += next->indexCount;
                continue;
            }
            draw(GL_TRIANGLES, run.firstIndex, run.indexCount);
            usePieceOf(p, m_onCard.triangles);
            run = *next;
        }
        draw(GL_TRIANGLES, run.firstIndex, run.indexCount);
        glDisable(GL_STENCIL_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        m_program.setUniformValue("model", QMatrix4x4());
        m_settings.set(S::Alpha, 1.0f);
    }

    const QVector3D accent = rgb(palette().color(QPalette::Highlight));
    if (m_solid) {
        glEnable(GL_POLYGON_OFFSET_FILL); // keeps the wireframe overlay on top of the faces
        glPolygonOffset(1.0f, 1.0f);
        GLuint picture = 0, light = 0; // those that are bound
        glBindTexture(GL_TEXTURE_2D, 0);
        const auto drawPart = [&](std::size_t p, const Mesh::Range& run, float alpha, bool isBlending) {
            const PartLook& part = m_looks[p];
            const bool isGlow = part.use == AlphaUse::Glow;
            m_settings.set(S::Pane, part.isPane ? 1.0f : 0.0f);
            if (part.texture && std::exchange(picture, part.texture) != part.texture)
                glBindTexture(GL_TEXTURE_2D, part.texture);
            m_settings.set(S::Textured, part.texture ? 1.0f : 0.0f);
            if (part.light && std::exchange(light, part.light) != part.light) {
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_2D, part.light);
                glActiveTexture(GL_TEXTURE0);
            }
            m_settings.set(S::Lightmapped, part.light ? 1.0f : 0.0f);
            // Cut-outs drop their see-through pixels with a clean edge; blended
            // effects fade with the texture's alpha (fully clear pixels dropped).
            m_settings.set(S::AlphaTest, part.use == AlphaUse::CutOut ? 0.5f : part.use == AlphaUse::Blend ? 0.02f : 0.0f);
            m_settings.set(S::TexAlpha, part.use == AlphaUse::Blend || isGlow ? 1.0f : 0.0f);
            m_settings.set(S::Lit, isGlow ? 0.0f : part.look.lit);
            m_settings.set(S::Specular, part.look.specular);
            m_settings.set(S::Shininess, part.look.shininess);
            m_settings.set(S::Rim, part.look.rim);
            m_settings.set(S::Alpha, isGlow && !part.darkens && !dark ? 0.35f : alpha);
            m_settings.set(S::Color, m_highlighted[p] ? part.color * 0.35f + accent * 0.65f : part.color);
            const bool isSurrounded = reflections && m_surroundingsReady && part.look.known && !isGlow && !part.light && !part.isOverlay;
            m_settings.set(S::Surrounded, isSurrounded ? 1.0f : 0.0f);
            if (isSurrounded) {
                m_settings.set(S::Mirror, QVector3D(part.shine.straight, part.shine.flat, part.shine.falloff));
                m_settings.set(S::Roughness, part.shine.roughness);
                m_settings.set(S::Metal, part.shine.metal);
                m_settings.set(S::Lacquer, part.shine.lacquer);
                if (isBlending) // what it mirrors is not see-through
                    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
            }
            if (isGlow) { // light flares are glows the game adds on top of the picture
                glEnable(GL_BLEND);
                // Added light on a dark background; on a light one that washes out, so it's laid over faintly.
                if (part.darkens) { // it takes light away
                    glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
                    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE);
                } else if (dark) {
                    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ZERO, GL_ONE); // the picture stays opaque
                } else {
                    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
                }
                glDepthMask(GL_FALSE);
            }
            usePieceOf(p, m_onCard.triangles);
            draw(GL_TRIANGLES, run.firstIndex, run.indexCount);
            if (isGlow)
                glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
            if ((isGlow || isSurrounded) && isBlending) { // back to the see-through pass's blending
                glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
            } else if (isGlow) {
                glDepthMask(GL_TRUE);
                glDisable(GL_BLEND);
            }
        };
        // Opaque parts first, then see-through ones (glass) blended over them.
        std::vector<std::pair<std::size_t, Mesh::Range>> clear;
        for (std::size_t p = 0; p < mesh.parts.size(); ++p) {
            const Mesh::Range* run = partVisible(p) && isInPicture(view, p, 1.0f) ? runOf(p) : nullptr;
            if (!run)
                continue;
            if (m_looks[p].look.alpha < 1.0f && !m_highlighted[p])
                clear.emplace_back(p, *run);
            else
                drawPart(p, *run, 1.0f, /*isBlending=*/false);
        }
        if (!clear.empty()) {
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE); // keep the picture opaque
            glDepthMask(GL_FALSE);
            // A car's panes have an outer and an inner side, each to be seen from there only. Both would mirror the sky, one
            // over the other, until nothing is seen through them. (Mirrored, the corners of a front go round the other way.)
            glFrontFace(m_mirror ? GL_CW : GL_CCW);
            for (const auto& [p, run] : clear) {
                if (m_looks[p].isGlass)
                    glEnable(GL_CULL_FACE);
                drawPart(p, run, m_looks[p].look.alpha, /*isBlending=*/true);
                if (m_looks[p].isGlass)
                    glDisable(GL_CULL_FACE);
            }
            glFrontFace(GL_CCW);
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
        }
        setPlain();
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_POLYGON_OFFSET_FILL);
    }

    const bool allEdges = m_wireframe || !m_solid;
    bool outlines = false;
    for (std::size_t p = 0; p < mesh.parts.size() && !outlines; ++p)
        outlines = partVisible(p) && m_looks[p].isOverlay;
    if ((allEdges || outlines) && haveEdges(allEdges)) {
        // Over faces: black, readable on every part; without faces: the text colour (black would vanish in dark mode).
        const QVector3D line = m_solid ? QVector3D(0, 0, 0) : rgb(palette().color(QPalette::Text));
        current = kNone; // (these are other indices)
        for (std::size_t p = 0; p < mesh.parts.size(); ++p) {
            const bool isOverlay = m_looks[p].isOverlay;
            if (!partVisible(p) || !runOf(p) || !(allEdges || isOverlay) || !isInPicture(view, p, 1.0f))
                continue;
            usePieceOf(p, m_edges.lines);
            m_settings.set(S::Color, m_highlighted[p] ? accent : isOverlay ? ownColor(mesh.parts[p].color) * (dark ? 1.0f : 0.6f) : line);
            draw(GL_LINES, static_cast<std::size_t>(m_edges.runs[p].first), static_cast<std::size_t>(m_edges.runs[p].count));
        }
    }
    for (int place = 0; place < 6; ++place)
        m_program.disableAttributeArray(place);
    m_program.release();
}

// ---- Turning it --------------------------------------------------------------------------

void ModelCanvas::mousePressEvent(QMouseEvent* event)
{
    m_lastMouse = event->position().toPoint();
    setCursor(Qt::ClosedHandCursor);
}

void ModelCanvas::mouseMoveEvent(QMouseEvent* event)
{
    const QPoint pos = event->position().toPoint();
    const QPoint delta = pos - m_lastMouse;
    m_lastMouse = pos;
    if (event->buttons() & Qt::LeftButton) {
        m_yaw += static_cast<float>(delta.x()) * 0.4f;
        m_pitch = std::clamp(m_pitch + static_cast<float>(delta.y()) * 0.4f, -89.0f, 89.0f);
    } else if (event->buttons() & (Qt::RightButton | Qt::MiddleButton)) {
        // Pan in the view plane, scaled so the model follows the cursor.
        const float scale = m_distance * 2.0f * std::tan(qDegreesToRadians(22.5f)) / static_cast<float>(height());
        const QMatrix4x4 inverse = viewMatrix().inverted();
        const QVector3D right = inverse.mapVector({1, 0, 0});
        const QVector3D up = inverse.mapVector({0, 1, 0});
        m_target -= right * static_cast<float>(delta.x()) * scale;
        m_target += up * static_cast<float>(delta.y()) * scale;
    } else {
        setCursor(Qt::OpenHandCursor);
        return;
    }
    update();
}

void ModelCanvas::mouseDoubleClickEvent(QMouseEvent*)
{
    resetView();
}

void ModelCanvas::wheelEvent(QWheelEvent* event)
{
    const float steps = static_cast<float>(event->angleDelta().y()) / 120.0f;
    // Close enough to look at a corner of a level, far enough to see it all.
    m_distance = std::clamp(m_distance * std::pow(0.85f, steps), m_radius * 0.002f, m_radius * 50.0f);
    update();
}

} // namespace viewer::app
