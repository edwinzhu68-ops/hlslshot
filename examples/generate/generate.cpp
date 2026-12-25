// Builds the meshes of the example scenes from scratch. The results are checked in, so this is only
// needed to change them:  .\build.cmd examples  and then  .\build\generate.exe examples
// SPDX-License-Identifier: MIT
//
// Raw meshes are written as NAME.vertices.bin (POSITION:3,NORMAL:3,TEXCOORD0:2,COLOR:4, 32-bit floats)
// and NAME.indices.bin (32-bit). COLOR.a holds ambient openness, measured by casting rays.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

using std::vector;
static const float PI = 3.14159265f;

struct V3 {
    float x = 0, y = 0, z = 0;
    V3 operator+(V3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    V3 operator-(V3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    V3 operator*(float s) const { return {x * s, y * s, z * s}; }
    V3 operator*(V3 o) const { return {x * o.x, y * o.y, z * o.z}; }
};
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
static float length(V3 a) { return std::sqrt(dot(a, a)); }
static V3 normalize(V3 a) { const float l = length(a); return l > 1e-12f ? a * (1 / l) : V3{0, 1, 0}; }
static V3 mix(V3 a, V3 b, float t) { return a + (b - a) * t; }
static float smooth(float low, float high, float x) { const float t = std::clamp((x - low) / (high - low), 0.f, 1.f); return t * t * (3 - 2 * t); }

static V3 turnY(V3 p, float degrees) { const float a = degrees * PI / 180, c = std::cos(a), s = std::sin(a); return {p.x * c + p.z * s, p.y, p.z * c - p.x * s}; }
static V3 turnZ(V3 p, float degrees) { const float a = degrees * PI / 180, c = std::cos(a), s = std::sin(a); return {p.x * c - p.y * s, p.x * s + p.y * c, p.z}; }
static V3 turnX(V3 p, float degrees) { const float a = degrees * PI / 180, c = std::cos(a), s = std::sin(a); return {p.x, p.y * c - p.z * s, p.y * s + p.z * c}; }

// 0xRRGGBB in sRGB to linear light.
static V3 rgb(unsigned hex)
{
    auto channel = [](unsigned v) { const float c = v / 255.f; return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); };
    return {channel(hex >> 16 & 255), channel(hex >> 8 & 255), channel(hex & 255)};
}

static std::mt19937 generator(7);
static float rnd(float low, float high) { return low + (high - low) * (generator() / 4294967296.f); }

struct Corner { V3 p, n, c; float u = 0, v = 0, open = 1; };
using Triangle = std::array<Corner, 3>;

struct Shape {
    vector<Triangle> triangles;

    void add(const Shape& other) { triangles.insert(triangles.end(), other.triangles.begin(), other.triangles.end()); }
    void flat(V3 a, V3 b, V3 c, V3 color)
    {
        const V3 n = normalize(cross(b - a, c - a));
        triangles.push_back({Corner{a, n, color}, Corner{b, n, color}, Corner{c, n, color}});
    }
    void blade(V3 root, V3 wide, V3 tip, V3 color)     // grass, lit as if it were part of the lawn
    {
        flat(root - wide, root + wide, tip, color);
        flat(root + wide, root - wide, tip, color);
        for (size_t i = triangles.size() - 2; i < triangles.size(); i++) for (Corner& c : triangles[i]) c.n = {0, 1, 0};
    }
    void quad(V3 a, V3 b, V3 c, V3 d, V3 color) { flat(a, b, c, color); flat(a, c, d, color); }
    template <class F> Shape map(F move) const      // for rotations and translations
    {
        Shape out = *this;
        const V3 origin = move(V3{});
        for (Triangle& t : out.triangles) for (Corner& c : t) { c.p = move(c.p); c.n = normalize(move(c.n) - origin); }
        return out;
    }
    Shape at(V3 offset) const { return map([=](V3 p) { return p + offset; }); }
    Shape turned(float degrees) const { return map([=](V3 p) { return turnY(p, degrees); }); }
    Shape rolled(float degrees) const { return map([=](V3 p) { return turnZ(p, degrees); }); }
    Shape pitched(float degrees) const { return map([=](V3 p) { return turnX(p, degrees); }); }
};

// Box around the origin with chamfered edges, which catch the light.
static Shape box(V3 size, V3 color, float bevel = 0.02f)
{
    const V3 h = size * 0.5f;
    const float b = std::min({bevel, h.x * 0.9f, h.y * 0.9f, h.z * 0.9f});
    // The corner in direction s, pushed out to the full size along one axis.
    auto corner = [&](V3 s, int axis) { return V3{s.x * (h.x - (axis == 0 ? 0 : b)), s.y * (h.y - (axis == 1 ? 0 : b)), s.z * (h.z - (axis == 2 ? 0 : b))}; };
    Shape out;
    auto outward = [&](V3 p, V3 q, V3 r) { if (dot(cross(q - p, r - p), p + q + r) < 0) std::swap(q, r); out.flat(p, q, r, color); };
    auto sign = [](int axis, float a, float b2, float c) { return axis == 0 ? V3{a, b2, c} : axis == 1 ? V3{c, a, b2} : V3{b2, c, a}; };
    for (int axis = 0; axis < 3; axis++)
        for (float side : {-1.f, 1.f}) {
            const V3 p = corner(sign(axis, side, -1, -1), axis), q = corner(sign(axis, side, 1, -1), axis), r = corner(sign(axis, side, 1, 1), axis), s = corner(sign(axis, side, -1, 1), axis);
            outward(p, q, r);
            outward(p, r, s);
            for (float other : {-1.f, 1.f}) {       // edge shared with the next axis
                const int next = (axis + 1) % 3;
                const V3 e0 = sign(axis, side, other, -1), e1 = sign(axis, side, other, 1);
                outward(corner(e0, axis), corner(e1, axis), corner(e1, next));
                outward(corner(e0, axis), corner(e1, next), corner(e0, next));
            }
        }
    for (float x : {-1.f, 1.f}) for (float y : {-1.f, 1.f}) for (float z : {-1.f, 1.f}) outward(corner({x, y, z}, 0), corner({x, y, z}, 1), corner({x, y, z}, 2));
    return out;
}

struct Ring { float radius, y; V3 color; };

// Surface of revolution, listed from top to bottom. Flat facets or smooth normals.
static Shape lathe(const vector<Ring>& rings, int sides, bool smoothNormals, float jitter = 0)
{
    vector<vector<V3>> p(rings.size(), vector<V3>(sides + 1));
    for (size_t i = 0; i < rings.size(); i++) {
        for (int k = 0; k < sides; k++) {
            const float a = 2 * PI * k / sides, r = rings[i].radius * (1 + rnd(-jitter, jitter));
            p[i][k] = {std::sin(a) * r, rings[i].y + (rings[i].radius > 0 ? rnd(-jitter, jitter) * 0.5f * rings[i].radius : 0), std::cos(a) * r};
        }
        p[i][sides] = p[i][0];
    }
    Shape out;
    for (size_t i = 0; i + 1 < rings.size(); i++)
        for (int k = 0; k < sides; k++) {
            const V3 quad[4] = {p[i][k], p[i + 1][k], p[i + 1][k + 1], p[i][k + 1]};
            const float dr = rings[i + 1].radius - rings[i].radius, dy = rings[i].y - rings[i + 1].y;
            auto corner = [&](int index) {
                const float a = 2 * PI * (k + (index >= 2)) / sides;
                const bool lower = index == 1 || index == 2;
                return Corner{quad[index], normalize({std::sin(a) * dy, dr, std::cos(a) * dy}), lower ? rings[i + 1].color : rings[i].color,
                              static_cast<float>(k + (index >= 2)) / sides, static_cast<float>(i + lower) / (rings.size() - 1)};
            };
            for (auto [a, b, c] : {std::array<int, 3>{0, 1, 2}, std::array<int, 3>{0, 2, 3}}) {
                if (length(cross(quad[b] - quad[a], quad[c] - quad[a])) < 1e-9f) continue;
                Triangle t = {corner(a), corner(b), corner(c)};
                if (!smoothNormals) { const V3 n = normalize(cross(quad[b] - quad[a], quad[c] - quad[a])); for (Corner& x : t) x.n = n; }
                out.triangles.push_back(t);
            }
        }
    return out;
}

static Shape cylinder(float radius, float height, int sides, V3 color)    // stands on y = 0
{
    Shape s = lathe({{0, height, color}, {radius, height, color}}, sides, true);
    s.add(lathe({{radius, height, color}, {radius, 0, color}}, sides, true));
    return s;
}

static Shape ball(V3 radius, V3 color, int sides, int rows, bool smoothNormals, float jitter = 0)
{
    vector<Ring> rings;
    for (int i = 0; i <= rows; i++) rings.push_back({std::sin(PI * i / rows), std::cos(PI * i / rows), color});
    rings.front().radius = rings.back().radius = 0;
    Shape s = lathe(rings, sides, smoothNormals, jitter);
    for (Triangle& t : s.triangles) {
        for (Corner& c : t) { c.p = c.p * radius; c.n = normalize(c.n * V3{1 / radius.x, 1 / radius.y, 1 / radius.z}); }
        if (!smoothNormals) { const V3 n = normalize(cross(t[1].p - t[0].p, t[2].p - t[0].p)); for (Corner& c : t) c.n = n; }
    }
    return s;
}

// Round bar from a to b, or a rope that sags in the middle.
static Shape bar(V3 a, V3 b, float radius, V3 color, int sides = 8, float sag = 0)
{
    Shape out;
    const int pieces = sag > 0 ? 10 : 1;
    auto along = [&](float t) { V3 p = mix(a, b, t); p.y -= sag * 4 * t * (1 - t); return p; };
    for (int i = 0; i < pieces; i++) {
        const V3 p = along(static_cast<float>(i) / pieces), q = along(static_cast<float>(i + 1) / pieces), d = normalize(q - p);
        const V3 side = normalize(cross(d, std::fabs(d.y) > 0.9f ? V3{1, 0, 0} : V3{0, 1, 0})), up = cross(side, d);
        for (int k = 0; k < sides; k++) {
            auto normal = [&](int n) { const float t = 2 * PI * n / sides; return side * std::cos(t) + up * std::sin(t); };
            const V3 n0 = normal(k), n1 = normal(k + 1);
            const Corner c0{p + n0 * radius, n0, color}, c1{p + n1 * radius, n1, color}, c2{q + n1 * radius, n1, color}, c3{q + n0 * radius, n0, color};
            out.triangles.push_back({c0, c2, c1});
            out.triangles.push_back({c0, c3, c2});
            if (i == pieces - 1) out.triangles.push_back({Corner{q, d, color}, Corner{c2.p, d, color}, Corner{c3.p, d, color}});
        }
    }
    for (Triangle& t : out.triangles) if (dot(cross(t[1].p - t[0].p, t[2].p - t[0].p), t[0].n) < 0) std::swap(t[1], t[2]);
    return out;
}

// ---- ambient openness ----

static bool hit(V3 origin, V3 direction, float reach, const Triangle& t)   // Moller and Trumbore, 1997
{
    const V3 e1 = t[1].p - t[0].p, e2 = t[2].p - t[0].p, h = cross(direction, e2);
    const float det = dot(e1, h);
    if (std::fabs(det) < 1e-9f) return false;
    const V3 s = origin - t[0].p;
    const float u = dot(s, h) / det;
    if (u < 0 || u > 1) return false;
    const V3 q = cross(s, e1);
    const float v = dot(direction, q) / det;
    if (v < 0 || u + v > 1) return false;
    const float distance = dot(e2, q) / det;
    return distance > 1e-4f && distance < reach;
}

struct Blockers {                       // a uniform grid is enough for scenes this small
    static constexpr int N = 40;
    V3 low{1e9f, 1e9f, 1e9f}, cell;
    vector<Triangle> triangles;
    vector<vector<unsigned>> cells;

    explicit Blockers(const vector<Triangle>& source) : triangles(source), cells(N * N * N)
    {
        V3 high = low * -1;
        for (const Triangle& t : triangles) for (const Corner& c : t) {
            low = {std::min(low.x, c.p.x), std::min(low.y, c.p.y), std::min(low.z, c.p.z)};
            high = {std::max(high.x, c.p.x), std::max(high.y, c.p.y), std::max(high.z, c.p.z)};
        }
        cell = (high - low) * (1.0001f / N) + V3{1e-5f, 1e-5f, 1e-5f};
        for (unsigned i = 0; i < triangles.size(); i++) {
            const Triangle& t = triangles[i];
            int from[3], to[3];
            for (int k = 0; k < 3; k++) {
                auto part = [k](V3 v) { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
                const float a = std::min({part(t[0].p), part(t[1].p), part(t[2].p)}), b = std::max({part(t[0].p), part(t[1].p), part(t[2].p)});
                from[k] = std::clamp(static_cast<int>((a - part(low)) / part(cell)), 0, N - 1);
                to[k] = std::clamp(static_cast<int>((b - part(low)) / part(cell)), 0, N - 1);
            }
            for (int x = from[0]; x <= to[0]; x++) for (int y = from[1]; y <= to[1]; y++) for (int z = from[2]; z <= to[2]; z++) cells[(x * N + y) * N + z].push_back(i);
        }
    }
    bool blocked(V3 origin, V3 direction, float reach) const
    {
        const float step = std::min({cell.x, cell.y, cell.z}) * 0.5f;       // short steps along the ray, cell by cell
        int previous = -1;
        for (float d = 0; d < reach + step; d += step) {
            const V3 p = origin + direction * d - low;
            const int x = static_cast<int>(std::floor(p.x / cell.x)), y = static_cast<int>(std::floor(p.y / cell.y)), z = static_cast<int>(std::floor(p.z / cell.z));
            if (x < 0 || y < 0 || z < 0 || x >= N || y >= N || z >= N) { if (d > 0) return false; continue; }
            const int index = (x * N + y) * N + z;
            if (index == previous) continue;
            previous = index;
            for (unsigned i : cells[index]) if (hit(origin, direction, reach, triangles[i])) return true;
        }
        return false;
    }
};

// Splits long triangles so that the per-vertex openness has enough points to live on.
static void refine(Shape& shape, float limit)
{
    for (size_t i = 0; i < shape.triangles.size();) {
        const Triangle t = shape.triangles[i];
        int longest = 0;
        for (int k = 1; k < 3; k++) if (length(t[k].p - t[(k + 1) % 3].p) > length(t[longest].p - t[(longest + 1) % 3].p)) longest = k;
        const Corner a = t[longest], b = t[(longest + 1) % 3], c = t[(longest + 2) % 3];
        if (length(a.p - b.p) <= limit) { i++; continue; }
        const Corner m{mix(a.p, b.p, 0.5f), normalize(a.n + b.n), mix(a.c, b.c, 0.5f), (a.u + b.u) / 2, (a.v + b.v) / 2, (a.open + b.open) / 2};
        shape.triangles[i] = {a, m, c};
        shape.triangles.push_back({m, b, c});
    }
}

static void measureOpenness(Shape& shape, const Blockers& blockers, float reach)
{
    vector<V3> rays;                    // cosine-weighted directions around +z
    for (int i = 0; i < 128; i++) { const float r = std::sqrt((i + 0.5f) / 128), a = i * 2.39996323f; rays.push_back({r * std::cos(a), r * std::sin(a), std::sqrt(1 - r * r)}); }
    vector<std::thread> workers;
    const unsigned count = std::max(1u, std::thread::hardware_concurrency() / 2);
    for (unsigned w = 0; w < count; w++)
        workers.emplace_back([&, w] {
            for (size_t i = w; i < shape.triangles.size(); i += count)
                for (Corner& c : shape.triangles[i]) {
                    const V3 side = normalize(cross(c.n, std::fabs(c.n.y) > 0.9f ? V3{1, 0, 0} : V3{0, 1, 0})), up = cross(c.n, side);
                    const V3 middle = (shape.triangles[i][0].p + shape.triangles[i][1].p + shape.triangles[i][2].p) * (1 / 3.f);
                    const V3 origin = mix(c.p, middle, 0.03f) + c.n * 0.006f;
                    float open = 0;
                    for (const V3& r : rays) open += !blockers.blocked(origin, side * r.x + up * r.y + c.n * r.z, reach);
                    c.open = open / rays.size();
                }
        });
    for (std::thread& t : workers) t.join();
}

// ---- files ----

static void writeRaw(const std::filesystem::path& base, const Shape& shape)
{
    std::map<std::array<int, 12>, unsigned> known;
    vector<float> vertices;
    vector<unsigned> indices;
    for (const Triangle& t : shape.triangles)
        for (const Corner& c : t) {
            const float values[12] = {c.p.x, c.p.y, c.p.z, c.n.x, c.n.y, c.n.z, c.u, c.v, c.c.x, c.c.y, c.c.z, c.open};
            std::array<int, 12> key;
            for (int k = 0; k < 12; k++) key[k] = static_cast<int>(std::lround(values[k] * (k == 11 ? 40 : 2000)));     // merge equal vertices
            auto [it, isNew] = known.emplace(key, static_cast<unsigned>(vertices.size() / 12));
            if (isNew) vertices.insert(vertices.end(), values, values + 12);
            indices.push_back(it->second);
        }
    std::filesystem::create_directories(base.parent_path());
    auto write = [](std::filesystem::path path, const char* suffix, const void* data, size_t bytes) {
        path += suffix;
        std::ofstream(path, std::ios::binary).write(static_cast<const char*>(data), bytes);
    };
    write(base, ".vertices.bin", vertices.data(), vertices.size() * 4);
    write(base, ".indices.bin", indices.data(), indices.size() * 4);
    printf("%s: %zu vertices, %zu triangles\n", base.filename().string().c_str(), vertices.size() / 12, indices.size() / 3);
}

static void writeObj(const std::filesystem::path& path, const Shape& shape, const char* title)
{
    std::filesystem::create_directories(path.parent_path());
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb")) { printf("cannot write %s\n", path.string().c_str()); exit(1); }
    fprintf(f, "# %s, made by examples/generate/generate.cpp\n", title);
    for (const Triangle& t : shape.triangles) for (const Corner& c : t) fprintf(f, "v %.4f %.4f %.4f %.4f %.4f %.4f\nvt %.4f %.4f\nvn %.4f %.4f %.4f\n", c.p.x, c.p.y, c.p.z, c.c.x, c.c.y, c.c.z, c.u, 1 - c.v, c.n.x, c.n.y, c.n.z);
    for (size_t i = 0; i < shape.triangles.size(); i++) { const size_t n = i * 3 + 1; fprintf(f, "f %zu/%zu/%zu %zu/%zu/%zu %zu/%zu/%zu\n", n, n, n, n + 1, n + 1, n + 1, n + 2, n + 2, n + 2); }
    fclose(f);
    printf("%s: %zu triangles\n", path.filename().string().c_str(), shape.triangles.size());
}

// ---- hot-air balloon ----

static void makeBalloon(const std::filesystem::path& folder)
{
    const float mouth = 2.05f, bulb = 2.0f, center = mouth + 2.9f;
    const int gores = 20, across = gores * 10, down = 96;

    // Outline of the envelope: a sphere that turns into a straight cone at 125 degrees from the top.
    const float bend = 125 * PI / 180, straight = 2.12f, total = bulb * bend + straight;
    auto outline = [&](float t) {
        const float s = t * total;
        if (s < bulb * bend) return std::array<float, 2>{bulb * std::sin(s / bulb), center + bulb * std::cos(s / bulb)};
        const float rest = s - bulb * bend;
        return std::array<float, 2>{bulb * std::sin(bend) + std::cos(bend) * rest, center + bulb * std::cos(bend) - std::sin(bend) * rest};
    };
    auto point = [&](float u, float t) {
        const auto o = outline(std::clamp(t, 0.f, 1.f));
        const float a = u * 2 * PI, bulge = 1 + 0.045f * std::pow(std::fabs(std::sin(gores * a / 2)), 0.8f) * smooth(0, 0.12f, t) * smooth(1.05f, 0.7f, t);
        return V3{std::sin(a) * o[0] * bulge, o[1], std::cos(a) * o[0] * bulge};
    };
    Shape envelope;
    auto corner = [&](int x, int y) {
        const float u = static_cast<float>(x) / across, t = static_cast<float>(y) / down, e = 0.002f;
        const float t0 = std::max(t, 0.004f);
        const V3 n = normalize(cross(point(u, t0 + e) - point(u, t0 - e), point(u + e, t0) - point(u - e, t0)));
        return Corner{point(u, t), n, {1, 1, 1}, u, t};
    };
    for (int y = 0; y < down; y++)
        for (int x = 0; x < across; x++) {
            const Corner a = corner(x, y), b = corner(x, y + 1), c = corner(x + 1, y + 1), d = corner(x + 1, y);
            envelope.triangles.push_back({a, b, c});
            if (y > 0) envelope.triangles.push_back({a, c, d});
        }

    const V3 wickerLight = rgb(0xC9964F), wickerDark = rgb(0x9A6530), leather = rgb(0x5A2E1C), steel = rgb(0xB9BEC4), rope = rgb(0xE4D3A8), brass = rgb(0xD9A441);
    const float floor = 0.62f, height = 0.62f, half = 0.40f;
    Shape rig;
    // Woven basket: small blocks that alternate in depth and shade.
    rig.add(box({half * 2 - 0.04f, 0.05f, half * 2 - 0.04f}, wickerDark).at({0, floor, 0}));
    for (int side = 0; side < 4; side++)
        for (int row = 0; row < 8; row++)
            for (int column = 0; column < 9; column++) {
                const bool front = (row + column) % 2 == 0;
                const float w = half * 2 / 9, h = height / 8;
                rig.add(box({w * (front ? 1.05f : 0.95f), h * 0.86f, 0.035f}, front ? wickerLight : wickerDark, 0.012f)
                            .at({-half + w * (column + 0.5f), floor + h * (row + 0.5f), half + (front ? 0.012f : 0)}).turned(side * 90.f));
            }
    for (int side = 0; side < 4; side++) {
        rig.add(bar(turnY({-half - 0.02f, floor + height, half + 0.01f}, side * 90.f), turnY({half + 0.02f, floor + height, half + 0.01f}, side * 90.f), 0.045f, leather, 12));
        rig.add(bar(turnY({-half - 0.02f, floor, half + 0.01f}, side * 90.f), turnY({half + 0.02f, floor, half + 0.01f}, side * 90.f), 0.03f, leather, 10));
        const V3 post = turnY({half, 0, half}, side * 90.f);
        rig.add(ball({0.05f, 0.05f, 0.05f}, leather, 12, 8, true).at({post.x, floor + height, post.z}));
        rig.add(bar({post.x, floor, post.z}, {post.x, floor + height, post.z}, 0.032f, leather, 10));
        rig.add(bar({post.x, floor + height, post.z}, {post.x * 0.62f, 1.72f, post.z * 0.62f}, 0.018f, steel));
        // burner frame
        rig.add(bar(turnY({-half * 0.62f, 1.72f, half * 0.62f}, side * 90.f), turnY({half * 0.62f, 1.72f, half * 0.62f}, side * 90.f), 0.02f, steel));
        // sandbags
        for (float x : {-0.2f, 0.2f}) {
            const V3 hang = turnY({x, floor + height * 0.42f, half + 0.10f}, side * 90.f);
            rig.add(ball({0.075f, 0.11f, 0.065f}, rgb(0xB8A27A), 14, 10, true).at(hang));
            rig.add(bar(hang + V3{0, 0.1f, 0}, turnY({x, floor + height, half + 0.05f}, side * 90.f), 0.009f, rope, 6));
        }
    }
    rig.add(bar({-half * 0.62f, 1.72f, 0}, {half * 0.62f, 1.72f, 0}, 0.018f, steel));
    rig.add(lathe({{0, 1.80f, brass}, {0.05f, 1.80f, brass}, {0.10f, 1.82f, brass}, {0.10f, 1.70f, steel}, {0.055f, 1.62f, steel}, {0.055f, 1.54f, steel}, {0, 1.54f, steel}}, 24, true));
    // Ropes from the burner frame to the mouth of the envelope, and the hoop they are tied to.
    const float mouthRadius = outline(1)[0];
    for (int k = 0; k < 24; k++) {
        const float a = 2 * PI * k / 24, b = 2 * PI * (k + 1) / 24;
        rig.add(bar({std::sin(a) * mouthRadius, mouth + 0.02f, std::cos(a) * mouthRadius}, {std::sin(b) * mouthRadius, mouth + 0.02f, std::cos(b) * mouthRadius}, 0.022f, leather));
        if (k % 2) continue;
        const float corner4 = std::floor(k / 6.f) * 90 + 45;
        const V3 tie = turnY({0, 1.72f, half * 0.62f * 1.41f}, corner4);
        rig.add(bar(tie, {std::sin(a) * mouthRadius, mouth + 0.02f, std::cos(a) * mouthRadius}, 0.009f, rope, 6));
    }

    // Round meadow that the balloon is moored to.
    const V3 grass = rgb(0x7FA650), earth = rgb(0x7A5638), stone = rgb(0xA9A59B);
    Shape meadow;
    meadow.add(lathe({{0, 0, grass}, {0.8f, 0, grass}, {1.6f, 0, grass}, {2.05f, 0, grass}, {2.15f, -0.05f, grass}, {2.17f, -0.12f, rgb(0x5F8240)}}, 72, true));
    meadow.add(lathe({{2.10f, -0.10f, earth}, {2.12f, -0.34f, earth}, {0, -0.34f, earth}}, 72, true));
    for (int k = 0; k < 34; k++) {      // ring of stones around the soil
        const float a = 360.f * k / 34;
        meadow.add(box({0.36f + rnd(-0.03f, 0.03f), 0.18f + rnd(-0.03f, 0.03f), 0.16f}, stone * rnd(0.8f, 1.1f), 0.04f).at({0, -0.26f, 2.12f}).turned(a));
    }
    for (int k = 0; k < 4; k++) {       // pegs and mooring ropes
        const V3 peg = turnY({0, 0, 1.62f}, k * 90 + 45.f), from = turnY({0, floor + 0.02f, half * 1.41f}, k * 90 + 45.f);
        meadow.add(bar(peg - V3{0, 0.05f, 0}, peg * 1.04f + V3{0, 0.2f, 0}, 0.035f, rgb(0x6B4423), 8));
        meadow.add(bar(from, peg + V3{0, 0.13f, 0}, 0.014f, rope, 6, 0.05f));
    }
    const V3 mast = turnY({0, 0, 1.78f}, 8);    // windsock
    meadow.add(bar(mast - V3{0, 0.05f, 0}, mast + V3{0, 1.25f, 0}, 0.022f, rgb(0xE8E4DA), 10));
    meadow.add(ball({0.035f, 0.035f, 0.035f}, brass, 12, 8, true).at(mast + V3{0, 1.27f, 0}));
    vector<Ring> sock;
    for (int k = 0; k < 5; k++) {               // two rings per stripe keep the color change crisp
        const V3 color = k % 2 ? rgb(0xF4EBD6) : rgb(0xE2592B);
        sock.push_back({0.125f - 0.013f * k, -0.15f * k, color});
        sock.push_back({0.125f - 0.013f * (k + 1), -0.15f * (k + 1), color});
    }
    sock.push_back({0, -0.75f, rgb(0x6A2A15)});
    meadow.add(lathe(sock, 20, true).rolled(68).at(mast + V3{0.03f, 1.14f, 0}));
    for (int k = 0; k < 240; k++) {     // grass tufts and small flowers
        const float a = rnd(0, 360), r = std::sqrt(rnd(0.02f, 1)) * 2.0f;
        const V3 root = turnY({0, 0, r}, a);
        const bool flower = k % 6 == 0;
        for (int blade = 0; blade < 4; blade++) {
            const V3 lean = turnY({0, rnd(0.07f, 0.15f), rnd(0.02f, 0.06f)}, rnd(0, 360)), wide = turnY({0.013f, 0, 0}, rnd(0, 180));
            const V3 color = mix(rgb(0x5E8A35), rgb(0xA4C465), rnd(0, 1));
            meadow.blade(root, wide, root + lean, color);
        }
        if (flower) meadow.add(ball({0.03f, 0.022f, 0.03f}, k % 12 ? rgb(0xF6F0DC) : rgb(0xF2B632), 8, 4, true).at(root + V3{0, 0.12f, 0}));
    }

    vector<Triangle> all = rig.triangles;
    all.insert(all.end(), envelope.triangles.begin(), envelope.triangles.end());
    all.insert(all.end(), meadow.triangles.begin(), meadow.triangles.end());
    const Blockers blockers(all);
    refine(meadow, 0.2f);
    refine(rig, 0.3f);
    measureOpenness(envelope, blockers, 1.5f);
    measureOpenness(rig, blockers, 1.5f);
    measureOpenness(meadow, blockers, 1.5f);
    writeRaw(folder / "envelope", envelope);
    writeRaw(folder / "rig", rig);
    writeRaw(folder / "meadow", meadow);
}

// ---- windmill diorama ----

static float ripple(float x, float z) { return std::sin(x * 2.1f + 1.3f) * std::cos(z * 1.7f - 0.4f) + 0.5f * std::sin(x * 4.3f - z * 3.1f); }
static float around(float x, float z, float cx, float cz, float r) { const float dx = x - cx, dz = z - cz; return std::exp(-(dx * dx + dz * dz) / (r * r)); }
static float pondDistance(float x, float z) { const float dx = (x - 2.15f) / 1.35f, dz = (z - 1.75f) / 1.0f; return std::sqrt(dx * dx + dz * dz) + 0.06f * std::sin(std::atan2(dz, dx) * 3); }
static float ground(float x, float z)
{
    float h = 0.05f * ripple(x, z) + 1.0f * around(x, z, -1.7f, -1.9f, 1.9f) + 0.25f * around(x, z, 2.6f, -2.6f, 1.6f);
    return h - 0.55f * smooth(1.25f, 0.55f, pondDistance(x, z));
}
// Center line of the footpath: from the front edge past the cottage up to the mill.
static V3 path(float t)
{
    const V3 p[5] = {{0.5f, 0, 4.5f}, {0.25f, 0, 2.6f}, {0.35f, 0, 0.9f}, {-0.5f, 0, -0.2f}, {-1.55f, 0, -0.95f}};
    const float s = t * 3.9999f;        // Catmull-Rom spline through the points
    const int i = static_cast<int>(s);
    const float f = s - i;
    const V3 a = p[std::max(i - 1, 0)], b = p[i], c = p[i + 1], d = p[std::min(i + 2, 4)];
    return (b * 2 + (c - a) * f + (a * 2 - b * 5 + c * 4 - d) * (f * f) + (b * 3 - a - c * 3 + d) * (f * f * f)) * 0.5f;
}
static float pathDistance(float x, float z)
{
    float best = 1e9f;
    for (int i = 0; i <= 60; i++) { const V3 p = path(i / 60.f); best = std::min(best, std::hypot(p.x - x, p.z - z)); }
    return best;
}

static Shape pine(float height, V3 color)
{
    Shape tree = cylinder(height * 0.035f, height * 0.3f, 7, rgb(0x6B4A2F));
    const int tiers = 5;
    for (int i = 0; i < tiers; i++) {
        const float t = static_cast<float>(i) / tiers, low = height * (0.16f + t * 0.66f), r = height * 0.26f * (1 - t * 0.80f), h = height * 0.30f;
        const V3 shade = mix(color * 0.72f, color * 1.2f, t);
        tree.add(lathe({{0, low + h, shade * 1.15f}, {r * 0.52f, low + h * 0.42f, shade}, {r, low, shade * 0.9f}, {r * 0.35f, low + h * 0.12f, shade * 0.5f}, {0, low + h * 0.15f, shade * 0.5f}}, 10, false, 0.09f).turned(rnd(0, 60)));
    }
    return tree;
}

static Shape leafTree(float height, V3 color)
{
    Shape tree = bar({0, 0, 0}, {0.03f, height * 0.6f, 0}, height * 0.045f, rgb(0x71502F), 8);
    const float r = height * 0.27f;
    const V3 middle[5] = {{0, height * 0.72f, 0}, {r * 0.75f, height * 0.60f, r * 0.2f}, {-r * 0.7f, height * 0.62f, r * 0.3f}, {0.1f * r, height * 0.58f, -r * 0.7f}, {0, height * 0.88f, 0.1f * r}};
    const float size[5] = {1, 0.72f, 0.75f, 0.7f, 0.68f};
    for (int i = 0; i < 5; i++) tree.add(ball({r * size[i], r * size[i] * 0.88f, r * size[i]}, color * (0.85f + 0.1f * i), 10, 7, false, 0.07f).at(middle[i]));
    return tree;
}

static void makeDiorama(const std::filesystem::path& folder)
{
    const V3 grass = rgb(0x86A84C), grassDark = rgb(0x5E8A40), sand = rgb(0xD9BE8A), mud = rgb(0x4F6B5C), soil = rgb(0x6E4B33), dirt = rgb(0xC7A673);
    const V3 plaster = rgb(0xF1E6D0), timber = rgb(0x6A4128), roofRed = rgb(0xB5492F), stone = rgb(0x9C978D), cloth = rgb(0xF4EBD6);
    const float radius = 4.5f;
    Shape land, props, sails, windows, water;
    Shape trim;     // frames, timbers and doors: too small for per-vertex openness, so they do not count as blockers

    // Terrain, colored per facet.
    auto spot = [&](float ring, float a) { const float x = std::sin(a) * ring, z = std::cos(a) * ring; return V3{x, ground(x, z), z}; };
    const int rings = 46, sides = 150;
    for (int i = 0; i < rings; i++)
        for (int k = 0; k < sides; k++) {
            const float r0 = radius * i / rings, r1 = radius * (i + 1) / rings, a0 = 2 * PI * k / sides, a1 = 2 * PI * (k + 1) / sides;
            const V3 p[4] = {spot(r0, a0), spot(r1, a0), spot(r1, a1), spot(r0, a1)};
            const V3 m = (p[0] + p[1] + p[2] + p[3]) * 0.25f;
            const float pond = pondDistance(m.x, m.z), lane = pathDistance(m.x, m.z) + 0.05f * ripple(m.x * 3, m.z * 3);
            V3 color = mix(grass, grassDark, std::clamp(0.45f + 0.35f * ripple(m.x * 0.9f + 2, m.z * 0.9f), 0.f, 1.f)) * rnd(0.95f, 1.05f);
            color = mix(color, dirt * rnd(0.95f, 1.05f), smooth(0.34f, 0.22f, lane));
            color = mix(color, sand, smooth(1.28f, 1.14f, pond));
            color = mix(color, mud, smooth(1.0f, 0.8f, pond));
            if (i) land.flat(p[0], p[1], p[2], color), land.flat(p[0], p[2], p[3], color);
            else land.flat(p[0], p[1], p[2], color);
        }
    for (int k = 0; k < sides; k++) {   // soil under the edge
        const V3 a = spot(radius, 2 * PI * k / sides), b = spot(radius, 2 * PI * (k + 1) / sides);
        auto down = [](V3 p, float y, float s) { return V3{p.x * s, y, p.z * s}; };
        land.quad(a, down(a, a.y - 0.10f, 1.004f), down(b, b.y - 0.10f, 1.004f), b, grassDark);
        land.quad(down(a, a.y - 0.10f, 0.998f), down(a, -0.62f, 0.998f), down(b, -0.62f, 0.998f), down(b, b.y - 0.10f, 0.998f), soil * (0.9f + 0.1f * std::sin(k * 1.7f)));
    }
    const V3 wood = rgb(0x7A5237);
    Shape base = lathe({{4.42f, -0.60f, wood}, {4.72f, -0.60f, wood}, {4.78f, -0.66f, wood}, {4.78f, -0.90f, wood}, {4.72f, -0.96f, wood}, {4.62f, -0.96f, wood}, {4.62f, -1.02f, wood * 0.6f}, {0, -1.02f, wood * 0.6f}}, 216, false);
    vector<float> stave(72);
    for (float& s : stave) s = rnd(0.72f, 1.25f);
    for (Triangle& t : base.triangles) {        // every three facets are one stave of the wooden base
        const V3 m = t[0].p + t[1].p + t[2].p;
        const int part = static_cast<int>((std::atan2(m.x, m.z) / (2 * PI) + 1) * 216) % 216;
        for (Corner& c : t) c.c = c.c * stave[part / 3];
    }
    land.add(base);
    for (int k = 0; k < 72; k++) for (float r : {4.722f, 4.782f}) {     // joints between the staves
        const bool top = r < 4.75f;
        const V3 a = turnY({0, top ? -0.598f : -0.665f, top ? 4.44f : r}, k * 5.f), b = turnY({0, top ? -0.598f : -0.895f, r}, k * 5.f);
        land.add(bar(a, b, 0.008f, wood * 0.25f, 4));
    }

    for (int k = 0; k < 72; k++) {
        const float a0 = 2 * PI * k / 72, a1 = 2 * PI * (k + 1) / 72, y = -0.17f;
        auto shore = [&](float a) { return V3{2.15f + 1.35f * 1.12f * std::cos(a), y, 1.75f + 1.12f * std::sin(a)}; };
        water.flat({2.15f, y, 1.75f}, shore(a1), shore(a0), {1, 1, 1});
    }

    // Windmill on the hill.
    const V3 mill = {-1.7f, ground(-1.7f, -1.9f) - 0.05f, -1.9f};
    const float facing = 30;            // toward the camera
    Shape tower;
    tower.add(lathe({{0.78f, 0.34f, stone}, {0.90f, 0.34f, stone}, {0.94f, 0.30f, stone}, {0.98f, -0.4f, stone * 0.8f}}, 8, false));
    tower.add(lathe({{0.50f, 2.55f, plaster}, {0.66f, 1.45f, plaster}, {0.847f, 0.341f, plaster}}, 8, false));
    tower.add(lathe({{0.98f, 1.12f, timber}, {1.0f, 1.10f, timber}, {1.0f, 1.03f, timber}, {0.70f, 1.0f, timber}}, 8, false));
    tower.add(lathe({{0.68f, 1.12f, timber}, {0.98f, 1.12f, timber}}, 8, false));
    for (int k = 0; k < 16; k++) {
        const float a = k * 22.5f;
        const float r = k % 2 ? 0.95f * std::cos(PI / 8) : 0.95f, r2 = k % 2 ? 0.95f : 0.95f * std::cos(PI / 8);
        tower.add(bar(turnY({0, 1.1f, r}, a), turnY({0, 1.36f, r}, a), 0.018f, timber, 6));
        tower.add(bar(turnY({0, 1.36f, r}, a), turnY({0, 1.36f, r2}, a + 22.5f), 0.022f, timber, 6));
        if (k % 2 == 0) tower.add(bar(turnY({0, 0.78f, 0.74f}, a), turnY({0, 1.04f, 0.93f}, a), 0.022f, timber, 6));
    }
    tower.add(lathe({{0, 3.22f, roofRed}, {0.24f, 3.02f, roofRed}, {0.46f, 2.72f, roofRed * 0.95f}, {0.62f, 2.50f, roofRed * 0.85f}, {0.50f, 2.50f, timber}}, 8, false));
    tower.add(ball({0.045f, 0.07f, 0.045f}, rgb(0xD9A441), 10, 6, true).at({0, 3.27f, 0}));
    auto opening = [&](Shape& to, V3 at, float w, float h, float yaw, V3 frame) {     // framed window with a cross
        Shape s;
        s.add(box({w + 0.09f, 0.05f, 0.07f}, frame).at({0, h / 2, 0}));
        s.add(box({w + 0.13f, 0.05f, 0.10f}, frame).at({0, -h / 2, 0}));
        for (float x : {-1.f, 1.f}) s.add(box({0.05f, h, 0.07f}, frame).at({x * w / 2, 0, 0}));
        s.add(box({0.022f, h, 0.05f}, frame, 0.005f));
        s.add(box({w, 0.022f, 0.05f}, frame, 0.005f));
        to.add(s.at(at).turned(yaw));
        windows.add(box({w, h, 0.03f}, {1, 1, 1}, 0.001f).at(at).turned(yaw));
    };
    Shape glass;
    std::swap(glass, windows);          // collect the mill's windows separately, to move them with the mill
    Shape millTrim;
    opening(millTrim, {0, 1.72f, 0.60f}, 0.20f, 0.28f, 22.5f - 45, timber);
    opening(millTrim, {0, 1.72f, 0.60f}, 0.20f, 0.28f, 22.5f + 45, timber);
    millTrim.add(box({0.40f, 0.66f, 0.08f}, timber).at({0, 0.60f, 0.76f}).turned(22.5f));
    millTrim.add(box({0.30f, 0.56f, 0.10f}, rgb(0x3F6B6B)).at({0, 0.58f, 0.765f}).turned(22.5f));
    millTrim.add(ball({0.02f, 0.02f, 0.02f}, rgb(0xD9A441), 8, 6, true).at({0.1f, 0.58f, 0.83f}).turned(22.5f));
    for (int k = 0; k < 2; k++) tower.add(box({0.56f, 0.09f, 0.2f}, stone, 0.02f).at({0, 0.24f - k * 0.10f, 0.92f + k * 0.13f}).turned(22.5f));
    tower.add(bar({0, 2.66f, 0.2f}, {0, 2.70f, 0.90f}, 0.05f, timber, 10));
    refine(tower, 0.12f);
    const float lean = facing - 22.5f;
    props.add(tower.turned(lean).at(mill));
    trim.add(millTrim.turned(lean).at(mill));
    windows.add(glass.at({}));
    glass = windows.turned(lean).at(mill);
    windows = glass;

    // Four sails, modeled around the origin and turning in the xy plane; the scene file places them.
    sails.add(cylinder(0.09f, 0.14f, 12, timber).pitched(90).at({0, 0, -0.05f}));
    sails.add(ball({0.06f, 0.06f, 0.05f}, rgb(0xD9A441), 12, 8, true).at({0, 0, 0.1f}));
    for (int k = 0; k < 4; k++) {
        Shape s;
        s.add(box({0.055f, 1.62f, 0.05f}, timber, 0.012f).at({0, 0.81f, 0}));
        for (int bar2 = 0; bar2 < 8; bar2++) s.add(box({0.36f, 0.022f, 0.022f}, timber, 0.004f).at({0.16f, 0.36f + bar2 * 0.172f, 0.01f}));
        s.add(box({0.025f, 1.24f, 0.025f}, timber, 0.004f).at({0.34f, 0.96f, 0.01f}));
        for (int patch = 0; patch < 7; patch++) s.add(box({0.27f, 0.145f, 0.012f}, cloth * (patch % 2 ? 1.f : 0.93f), 0.004f).at({0.185f, 0.446f + patch * 0.172f, 0.0f}));
        sails.add(s.rolled(k * 90.f));
    }

    // Cottage.
    Shape house, front;     // front: everything that is nailed to the walls
    const float w = 1.5f, d = 1.05f, wall = 0.78f, peak = 0.72f;
    house.add(box({w + 0.12f, 0.30f, d + 0.12f}, stone, 0.03f).at({0, -0.02f, 0}));
    house.add(box({w, wall, d}, plaster, 0.01f).at({0, 0.1f + wall / 2, 0}));
    for (float x : {-1.f, 1.f}) {       // gables
        const V3 a{x * w / 2, 0.1f + wall, d / 2}, b{x * w / 2, 0.1f + wall, -d / 2}, c{x * w / 2, 0.1f + wall + peak, 0};
        if (x > 0) house.flat(a, b, c, plaster); else house.flat(b, a, c, plaster);
        front.add(bar({x * (w / 2 + 0.01f), 0.1f + wall, 0}, {x * (w / 2 + 0.01f), 0.1f + wall + peak * 0.9f, 0}, 0.032f, timber, 4));
        front.add(box({0.05f, 0.07f, d + 0.03f}, timber).at({x * w / 2, 0.1f + wall, 0}));
        for (float z : {-1.f, 1.f}) front.add(box({0.08f, wall, 0.08f}, timber).at({x * w / 2, 0.1f + wall / 2, z * d / 2}));
    }
    for (float z : {-1.f, 1.f}) {
        front.add(box({w + 0.03f, 0.07f, 0.05f}, timber).at({0, 0.1f + wall, z * d / 2}));
        const float slope = std::atan2(peak, d / 2) * 180 / PI;
        house.add(box({w + 0.30f, 0.02f, std::hypot(peak, d / 2) * 1.08f}, roofRed * 0.45f, 0.004f).pitched(z * slope).at({0, 0.1f + wall + 0.47f * peak, z * (d / 2) * 0.53f}));     // boards under the tiles
        const int rows = 6;
        for (int row = 0; row < rows; row++)        // overlapping shingles
            for (int k = 0; k < 9; k++) {
                const float t = (row + 0.5f) / rows * 1.16f - 0.13f, step = (w + 0.36f) / 9;
                const V3 at{-(w + 0.36f) / 2 + step * (k + 0.5f), 0.1f + wall + 0.05f + t * peak + (rows - row) * 0.002f, z * (d / 2) * (1 - t)};
                house.add(box({step * 0.96f, 0.045f, 0.21f}, roofRed * rnd(0.82f, 1.15f), 0.012f).pitched(z * (slope - 7)).at(at));
            }
    }
    house.add(box({w + 0.40f, 0.08f, 0.13f}, roofRed * 0.7f, 0.03f).at({0, 0.1f + wall + peak + 0.09f, 0}));
    house.add(box({0.24f, 0.80f, 0.24f}, stone, 0.02f).at({0.42f, 0.1f + wall + 0.55f, -0.22f}));
    house.add(box({0.31f, 0.07f, 0.31f}, stone * 0.8f, 0.02f).at({0.42f, 0.1f + wall + 0.96f, -0.22f}));
    front.add(box({0.40f, 0.64f, 0.06f}, timber).at({-0.28f, 0.42f, d / 2 + 0.01f}));
    front.add(box({0.31f, 0.56f, 0.07f}, rgb(0x3F6B6B)).at({-0.28f, 0.39f, d / 2 + 0.02f}));
    front.add(ball({0.02f, 0.02f, 0.02f}, rgb(0xD9A441), 8, 6, true).at({-0.18f, 0.39f, d / 2 + 0.07f}));
    house.add(box({0.52f, 0.08f, 0.22f}, stone, 0.02f).at({-0.28f, 0.06f, d / 2 + 0.12f}));
    glass = {};
    std::swap(glass, windows);
    opening(front, {0.32f, 0.52f, d / 2 + 0.01f}, 0.34f, 0.32f, 0, timber);
    opening(front, {0, 0.54f, w / 2 + 0.01f}, 0.34f, 0.32f, 90, timber);
    opening(front, {0, 1.16f, w / 2 + 0.01f}, 0.17f, 0.17f, 90, timber);
    opening(front, {0, 0.54f, w / 2 + 0.01f}, 0.34f, 0.32f, -90, timber);
    front.add(box({0.42f, 0.09f, 0.12f}, timber).at({0.32f, 0.30f, d / 2 + 0.09f}));     // flower box
    for (int k = 0; k < 9; k++) front.add(ball({0.035f, 0.035f, 0.035f}, k % 3 == 0 ? rgb(0xF2C14E) : k % 3 == 1 ? rgb(0xE4576B) : grassDark, 7, 5, false).at({0.15f + k * 0.042f, 0.37f + (k % 2) * 0.02f, d / 2 + 0.10f}));
    refine(house, 0.10f);
    const V3 home = {-1.55f, ground(-1.55f, 1.35f), 1.35f};
    const float homeYaw = 38;
    props.add(house.turned(homeYaw).at(home));
    trim.add(front.turned(homeYaw).at(home));
    windows = windows.turned(homeYaw).at(home);
    windows.add(glass);

    // Trees, kept away from buildings, path and pond.
    struct Tree { float x, z, height; bool pine; };
    const Tree trees[] = {{0.2f, -3.3f, 2.1f, true}, {0.95f, -2.75f, 1.7f, true}, {1.7f, -3.35f, 2.3f, true}, {2.45f, -2.6f, 1.8f, true}, {3.1f, -1.9f, 2.0f, true}, {1.75f, -2.0f, 1.3f, true},
                          {3.65f, -0.95f, 1.45f, true}, {-3.55f, -1.2f, 1.7f, true}, {-3.75f, -0.2f, 1.35f, true}, {-3.1f, -2.75f, 1.6f, true}, {2.5f, -0.55f, 1.55f, false}, {-3.35f, 1.1f, 1.7f, false},
                          {-2.75f, 2.75f, 1.35f, false}, {-0.6f, -3.95f, 1.35f, true}};
    for (const Tree& t : trees) {
        const V3 at{t.x, ground(t.x, t.z) - 0.03f, t.z};
        props.add((t.pine ? pine(t.height, mix(rgb(0x3F7350), rgb(0x5C8F4C), rnd(0, 1))) : leafTree(t.height, mix(rgb(0xD98E32), rgb(0xE3B04B), rnd(0, 1)))).turned(rnd(0, 360)).at(at));
    }
    for (int k = 0; k < 26; k++) {      // rocks, mostly on the shore
        const float a = k * 0.83f, far = k < 14 ? rnd(1.10f, 1.28f) : 0;
        const float x = k < 14 ? 2.15f + 1.35f * far * std::cos(a) : rnd(-3.6f, 3.6f), z = k < 14 ? 1.75f + far * std::sin(a) : rnd(-3.6f, 3.6f);
        if (std::hypot(x, z) > 4.2f || pathDistance(x, z) < 0.42f || std::hypot(x + 1.55f, z - 1.35f) < 1.25f || std::hypot(x + 1.7f, z + 1.9f) < 1.2f) continue;
        const float s = rnd(0.07f, 0.17f);
        props.add(ball({s * 1.3f, s * 0.8f, s}, stone * rnd(0.8f, 1.15f), 7, 5, false, 0.12f).turned(rnd(0, 360)).at({x, ground(x, z) + s * 0.2f, z}));
    }
    for (int k = 0; k < 420; k++) {     // grass
        const float a = rnd(0, 2 * PI), r = std::sqrt(rnd(0, 1)) * 4.35f, x = std::sin(a) * r, z = std::cos(a) * r;
        if (pondDistance(x, z) < 1.25f || pathDistance(x, z) < 0.3f || std::hypot(x + 1.55f, z - 1.35f) < 0.95f) continue;
        const V3 root{x, ground(x, z) - 0.01f, z}, color = mix(grassDark, rgb(0xB5C766), rnd(0, 1));
        for (int blade = 0; blade < 3; blade++) {
            const V3 tip = root + turnY({0, rnd(0.07f, 0.16f), rnd(0.01f, 0.06f)}, rnd(0, 360)), wide = turnY({0.016f, 0, 0}, rnd(0, 180));
            props.blade(root, wide, tip, color);
        }
    }
    for (int i = 1; i < 21; i++) {      // stepping stones
        const V3 p = path(i / 21.f), q = path((i + 0.3f) / 21.f), across = normalize(cross(q - p, {0, 1, 0}));
        const V3 at = p + across * (i % 2 ? 0.07f : -0.07f);
        props.add(lathe({{0, 0.035f, stone * 1.15f}, {0.10f, 0.035f, stone * 1.15f}, {0.125f, 0.0f, stone}, {0.125f, -0.05f, stone}}, 9, false, 0.10f).turned(rnd(0, 360)).at({at.x, ground(at.x, at.z) + 0.005f, at.z}));
    }
    V3 last;
    for (int i = 0; i < 7; i++) {       // fence along the right side of the path
        const V3 p = path(0.03f + i * 0.055f);
        V3 at{p.x + 0.52f, 0, p.z};
        at.y = ground(at.x, at.z);
        props.add(box({0.075f, 0.46f, 0.075f}, timber * 1.25f, 0.015f).turned(rnd(-6, 6)).at(at + V3{0, 0.17f, 0}));
        if (i) for (float y : {0.18f, 0.31f}) props.add(bar(last + V3{0, y, 0}, at + V3{0, y, 0}, 0.022f, timber * 1.4f, 6));
        last = at;
    }
    // Jetty and rowboat.
    for (int i = 0; i < 8; i++) props.add(box({0.13f, 0.035f, 0.44f}, rgb(0x94683F) * rnd(0.85f, 1.1f), 0.008f).at({0.93f + i * 0.145f, 0.02f, 1.55f}));
    for (float x : {1.05f, 1.5f, 1.92f}) for (float z : {1.36f, 1.74f}) props.add(bar({x, -0.5f, z}, {x, 0.12f, z}, 0.032f, timber, 7));
    Shape boat;
    const int ribs = 14;
    auto hull = [&](int i, float side, float level) {
        const float t = 2.f * i / ribs - 1, wide = std::pow(std::max(0.f, 1 - t * t * 0.96f), 0.6f) * 0.21f * (0.55f + 0.45f * level);
        return V3{t * (0.40f + 0.05f * level), level * 0.17f + t * t * 0.05f, side * wide};
    };
    const V3 paint = rgb(0x2F6F8F), inner = rgb(0xB98A55);
    for (int i = 0; i < ribs; i++) for (float s : {-1.f, 1.f}) {
        const V3 a = hull(i, s, 0), b = hull(i + 1, s, 0), c = hull(i + 1, s, 1), e = hull(i, s, 1), in{0, 0, -s * 0.02f};
        if (s > 0) { boat.quad(a, b, c, e, paint); boat.quad(b + in, a + in, e + in, c + in, inner); boat.quad(e, c, c + in, e + in, plaster);  }
        else { boat.quad(b, a, e, c, paint); boat.quad(a + in, b + in, c + in, e + in, inner); boat.quad(c, e, e + in, c + in, plaster); }
    }
    for (int i = 0; i < ribs; i++) {    // floor boards
        const V3 up{0, 0.03f, 0};
        boat.quad(hull(i, -1, 0) + up, hull(i, 1, 0) + up, hull(i + 1, 1, 0) + up, hull(i + 1, -1, 0) + up, inner);
    }
    for (float x : {-0.17f, 0.14f}) boat.add(box({0.09f, 0.02f, 0.34f}, inner * 1.2f, 0.005f).at({x, 0.12f, 0}));
    props.add(boat.turned(-28).at({2.45f, -0.185f, 2.0f}));
    for (int k = 0; k < 16; k++) {      // reeds
        const float a = rnd(-0.7f, 0.9f), x = 2.15f + 1.35f * rnd(0.88f, 1.02f) * std::cos(a), z = 1.75f + rnd(0.88f, 1.02f) * std::sin(a), h = rnd(0.28f, 0.5f);
        const V3 root{x, -0.25f, z}, tip = root + V3{rnd(-0.04f, 0.04f), h, rnd(-0.04f, 0.04f)};
        props.add(bar(root, tip, 0.009f, grassDark, 5));
        props.add(bar(tip, tip + V3{0, 0.09f, 0}, 0.02f, rgb(0x6B4423), 6));
    }
    for (int k = 0; k < 3; k++) {       // firewood and a barrel by the cottage
        props.add(bar(V3{-0.36f, 0.1f + 0.08f * (k == 2), 2.0f + 0.13f * k - (k == 2 ? 0.195f : 0)} + V3{0, ground(-0.5f, 2.0f), 0}, V3{-0.80f, 0.1f + 0.08f * (k == 2), 2.0f + 0.13f * k - (k == 2 ? 0.195f : 0)} + V3{0, ground(-0.5f, 2.0f), 0}, 0.06f, rgb(0xA87A4C), 8));
    }
    // Lantern at the bend of the path.
    const V3 post{-0.25f, ground(-0.25f, 0.55f), 0.55f};
    props.add(bar(post, post + V3{0, 0.95f, 0}, 0.028f, rgb(0x2E2F33), 8));
    props.add(lathe({{0, 1.24f, rgb(0x2E2F33)}, {0.10f, 1.14f, rgb(0x2E2F33)}, {0.02f, 1.12f, rgb(0x2E2F33)}}, 6, false).at(post));
    props.add(lathe({{0.02f, 0.97f, rgb(0x2E2F33)}, {0.07f, 0.95f, rgb(0x2E2F33)}, {0.02f, 0.93f, rgb(0x2E2F33)}}, 6, false).at(post));
    windows.add(lathe({{0.065f, 1.13f, {1, 1, 1}}, {0.05f, 0.96f, {1, 1, 1}}}, 6, false).at(post));
    printf("lantern at %.3f,%.3f,%.3f  sails at %.3f,%.3f,%.3f yaw %.1f\n", post.x, post.y + 1.05f, post.z,
           mill.x + 0.93f * std::sin(facing * PI / 180 - PI / 8), mill.y + 2.70f, mill.z + 0.93f * std::cos(facing * PI / 180 - PI / 8), lean);

    vector<Triangle> all = land.triangles;
    all.insert(all.end(), props.triangles.begin(), props.triangles.end());
    const Blockers blockers(all);
    props.add(trim);
    refine(props, 0.35f);
    measureOpenness(land, blockers, 1.2f);
    measureOpenness(props, blockers, 1.2f);
    writeRaw(folder / "land", land);
    writeRaw(folder / "props", props);
    writeRaw(folder / "sails", sails);
    writeRaw(folder / "windows", windows);
    writeRaw(folder / "water", water);
}

// ---- oil drum for the explosion ----

static void makeDrum(const std::filesystem::path& folder)
{
    const V3 paint{1, 1, 1}, bare{0.75f, 0.72f, 0.70f};
    Shape drum = lathe({{0, 0.86f, bare}, {0.27f, 0.86f, bare}, {0.27f, 0.90f, bare}, {0.30f, 0.90f, bare}}, 40, true);
    vector<Ring> side = {{0.30f, 0.90f, bare}, {0.30f, 0.87f, paint}};
    for (float y : {0.60f, 0.30f}) for (Ring r : {Ring{0.29f, y + 0.035f, paint}, Ring{0.305f, y + 0.012f, paint}, Ring{0.305f, y - 0.012f, paint}, Ring{0.29f, y - 0.035f, paint}}) side.push_back(r);
    side.push_back({0.30f, 0.03f, paint});
    side.push_back({0.30f, 0, bare});
    drum.add(lathe(side, 40, true));
    drum.add(lathe({{0.30f, 0, bare}, {0.275f, 0, bare}, {0.27f, 0.035f, paint}, {0, 0.035f, paint}}, 40, true));
    writeObj(folder / "drum.obj", drum, "Oil drum");
}

int main(int argc, char** argv)
{
    if (argc != 2) { printf("usage: generate EXAMPLES_FOLDER\n"); return 2; }
    const std::filesystem::path root = argv[1];
    makeBalloon(root / "balloon");
    makeDiorama(root / "diorama");
    makeDrum(root / "explosion");
    return 0;
}
