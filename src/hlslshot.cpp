// hlslshot - render a text scene with your own HLSL shaders to PNG, without a window or an engine.
// SPDX-License-Identifier: MIT
//
// Everything used here ships with Windows or the Windows SDK: Direct3D 11, the HLSL compiler
// (d3dcompiler_47.dll), DirectXMath and the Windows Imaging Component for image files.

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "post_shader.h"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowscodecs.lib")

namespace fs = std::filesystem;
namespace dx = DirectX;
using Microsoft::WRL::ComPtr;
using std::string;
using std::vector;

// ------------------------------------------------------------------------------------------------
// Small helpers
// ------------------------------------------------------------------------------------------------

[[noreturn]] static void fail(const string& message) { throw std::runtime_error(message); }

static void check(HRESULT hr, const string& what)
{
    if (FAILED(hr)) {
        char code[16];
        snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
        fail(what + " failed (" + code + ")");
    }
}

// Scene files, shader names and messages are UTF-8; file system calls use the wide API.
static fs::path fromUtf8(const string& s) { return fs::u8path(s); }
static string toUtf8(const fs::path& p) { return p.u8string(); }

static string readBytes(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) fail("cannot open " + toUtf8(path));
    return string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

static string readFile(const fs::path& path)
{
    string data = readBytes(path);
    if (data.compare(0, 3, "\xEF\xBB\xBF") == 0) data.erase(0, 3);
    return data;
}

static vector<string> split(const string& text, const string& separator)
{
    vector<string> parts;
    size_t begin = 0;
    for (size_t end; (end = text.find(separator, begin)) != string::npos; begin = end + separator.size())
        parts.push_back(text.substr(begin, end - begin));
    parts.push_back(text.substr(begin));
    return parts;
}

static float parseNumber(const string& text)
{
    try {
        size_t used = 0;
        const float value = std::stof(text, &used);
        if (used == text.size() && std::isfinite(value)) return value;
    } catch (const std::exception&) {
    }
    fail("'" + text + "' is not a number");
}

// ------------------------------------------------------------------------------------------------
// Scene description
// ------------------------------------------------------------------------------------------------

using Numbers = vector<float>;

// A value written as "1,2,3" is constant; "1,2,3->4,5,6->..." is interpolated through evenly spaced keys.
struct Track {
    vector<Numbers> keys;

    Numbers at(float progress) const
    {
        const float position = std::clamp(progress, 0.f, 1.f) * (keys.size() - 1);
        const size_t first = std::min(static_cast<size_t>(position), keys.size() - 1);
        const size_t second = std::min(first + 1, keys.size() - 1);
        Numbers value = keys[first];
        for (size_t i = 0; i < value.size(); i++)
            value[i] += (keys[second][i] - value[i]) * (position - first);
        return value;
    }
};

static Track parseTrack(const string& text, size_t expected = 0)
{
    Track track;
    for (const string& key : split(text, "->")) {
        Numbers numbers;
        for (const string& number : split(key, ",")) numbers.push_back(parseNumber(number));
        if (expected && numbers.size() != expected)
            fail("'" + key + "' needs " + std::to_string(expected) + " number(s)");
        if (!track.keys.empty() && numbers.size() != track.keys[0].size())
            fail("every key in '" + text + "' needs the same number of values");
        track.keys.push_back(numbers);
    }
    return track;
}

static Numbers parseFixed(const string& text, size_t expected)
{
    const Track track = parseTrack(text, expected);
    if (track.keys.size() > 1) fail("'" + text + "' cannot change over time");
    return track.keys[0];
}

struct TextureInfo { int line = 0; fs::path file; bool srgb = true; };
struct SamplerInfo { int line = 0; string filter = "anisotropic", wrap = "repeat"; };
struct MeshInfo { fs::path file, indices; string layout; };
struct ShaderInfo {
    fs::path file;
    string vertexEntry = "VSMain", pixelEntry = "PSMain";
    string blend = "opaque", cull = "back", depth;
    vector<std::pair<string, string>> defines;
};
struct DrawInfo {
    int line = 0;
    string shader, mesh;
    Track position, rotation, scale;
    bool billboard = false;
    int castShadow = -1;            // -1: decide from the shader's blend and depth mode
    unsigned count = 1;
    float begin = 0, end = -1;      // seconds; end < begin means the whole clip
    std::map<string, Track> values;
    std::map<string, string> textures;
};

struct Scene {
    unsigned width = 1280, height = 720, supersample = 2;
    unsigned frames = 1;
    float fps = 24;
    bool loop = false;
    bool transparent = false;
    Track background = parseTrack("0,0,0");
    Track eye = parseTrack("0,1,5"), target = parseTrack("0,0,0"), fov = parseTrack("35");
    float nearPlane = 0.1f, farPlane = 100;
    Track lightFrom = parseTrack("3,5,4"), lightColor = parseTrack("3,3,3");
    unsigned shadowPixels = 0;
    float shadowExtent = 10;
    Numbers shadowCenter = {0, 0, 0};
    std::map<string, float> post = {{"exposure", 1.f}, {"bloom", 0.f}, {"threshold", 1.f}, {"saturation", 1.f}, {"vignette", 0.f}};
    string tonemap = "aces";
    vector<fs::path> includes;
    std::map<string, Track> values;
    std::map<string, int> valueLines;   // where each of these values was set
    std::map<string, TextureInfo> textures;
    std::map<string, SamplerInfo> samplers;
    std::map<string, MeshInfo> meshes;
    std::map<string, ShaderInfo> shaders;
    vector<DrawInfo> draws;
};

// Splits a line on blanks. Double quotes protect blanks and '#'; '#' at the start of a word begins a comment.
static vector<string> tokenize(const string& line)
{
    vector<string> words;
    string word;
    bool quoted = false, any = false;
    for (char c : line) {
        if (c == '"') { quoted = !quoted; any = true; }
        else if (!quoted && (c == ' ' || c == '\t' || c == '\r')) { if (any) words.push_back(word); word.clear(); any = false; }
        else if (!quoted && c == '#' && !any) break;
        else { word += c; any = true; }
    }
    if (quoted) fail("missing closing quote");
    if (any) words.push_back(word);
    return words;
}

// The key=value words of one line. Every option has to be consumed, so typing errors are reported.
class Options {
public:
    Options(const vector<string>& words, size_t first)
    {
        for (size_t i = first; i < words.size(); i++) {
            const size_t equals = words[i].find('=');
            if (equals == string::npos || equals == 0) fail("expected name=value, found '" + words[i] + "'");
            if (!entries.emplace(words[i].substr(0, equals), words[i].substr(equals + 1)).second)
                fail("'" + words[i].substr(0, equals) + "' is given twice");
        }
    }
    bool take(const string& key, string& value)
    {
        auto it = entries.find(key);
        if (it == entries.end()) return false;
        value = it->second;
        entries.erase(it);
        return true;
    }
    string required(const string& key)
    {
        string value;
        if (!take(key, value)) fail("'" + key + "=' is required here");
        return value;
    }
    void number(const string& key, float& out) { string v; if (take(key, v)) out = parseNumber(v); }
    void integer(const string& key, unsigned& out, unsigned low, unsigned high)
    {
        string v;
        if (!take(key, v)) return;
        const float n = parseNumber(v);
        if (n != std::floor(n) || n < low || n > high)
            fail("'" + key + "' must be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
        out = static_cast<unsigned>(n);
    }
    void flag(const string& key, bool& out) { unsigned n = out; integer(key, n, 0, 1); out = n != 0; }
    void track(const string& key, Track& out, size_t size) { string v; if (take(key, v)) out = parseTrack(v, size); }
    void choice(const string& key, string& out, std::initializer_list<const char*> allowed)
    {
        string v;
        if (!take(key, v)) return;
        string list;
        for (const char* a : allowed) { if (v == a) { out = v; return; } list += string(list.empty() ? "" : ", ") + a; }
        fail("'" + key + "' must be one of: " + list);
    }
    void done() const { if (!entries.empty()) fail("unknown option '" + entries.begin()->first + "'"); }

    std::map<string, string> entries;
};

static Scene parseScene(const fs::path& file)
{
    Scene scene;
    const fs::path base = file.parent_path();
    std::istringstream text(readFile(file));
    string line;
    for (int number = 1; std::getline(text, line); number++) {
        try {
            const vector<string> words = tokenize(line);
            if (words.empty()) continue;
            const string& command = words[0];
            const bool named = command == "texture" || command == "sampler" || command == "mesh" || command == "shader";
            if (named && words.size() < 2) fail("'" + command + "' needs a name");
            if (command == "include") {
                if (words.size() != 2) fail("usage: include DIRECTORY");
                scene.includes.push_back(base / fromUtf8(words[1]));
                continue;
            }
            Options o(words, named ? 2 : 1);
            if (command == "image") {
                o.integer("width", scene.width, 8, 8192);
                o.integer("height", scene.height, 8, 8192);
                o.integer("supersample", scene.supersample, 1, 4);
                string v;
                if (o.take("background", v)) {
                    scene.transparent = v == "transparent";
                    if (!scene.transparent) scene.background = parseTrack(v, 3);
                }
            } else if (command == "clip") {
                o.integer("frames", scene.frames, 1, 100000);
                o.number("fps", scene.fps);
                o.flag("loop", scene.loop);
                if (scene.fps <= 0) fail("fps must be above 0");
            } else if (command == "camera") {
                o.track("eye", scene.eye, 3);
                o.track("target", scene.target, 3);
                o.track("fov", scene.fov, 1);
                o.number("near", scene.nearPlane);
                o.number("far", scene.farPlane);
                if (scene.nearPlane <= 0 || scene.farPlane <= scene.nearPlane) fail("camera needs 0 < near < far");
            } else if (command == "light") {
                o.track("from", scene.lightFrom, 3);
                o.track("color", scene.lightColor, 3);
            } else if (command == "shadow") {
                if (!scene.shadowPixels) scene.shadowPixels = 2048;
                o.integer("size", scene.shadowPixels, 16, 16384);
                o.number("extent", scene.shadowExtent);
                string v;
                if (o.take("center", v)) scene.shadowCenter = parseFixed(v, 3);
                if (scene.shadowExtent <= 0) fail("shadow extent must be above 0");
            } else if (command == "post") {
                for (auto& [key, value] : scene.post) o.number(key, value);
                o.choice("tonemap", scene.tonemap, {"aces", "none"});
            } else if (command == "set") {
                for (auto& [key, value] : o.entries) {
                    scene.values[key] = parseTrack(value);
                    scene.valueLines[key] = number;
                }
                o.entries.clear();
            } else if (command == "texture") {
                TextureInfo t;
                t.line = number;
                t.file = base / fromUtf8(o.required("file"));
                o.flag("srgb", t.srgb);
                scene.textures[words[1]] = t;
            } else if (command == "sampler") {
                SamplerInfo s;
                s.line = number;
                o.choice("filter", s.filter, {"anisotropic", "linear", "point"});
                o.choice("wrap", s.wrap, {"repeat", "clamp"});
                scene.samplers[words[1]] = s;
            } else if (command == "mesh") {
                MeshInfo m;
                m.file = base / fromUtf8(o.required("file"));
                string v;
                if (o.take("indices", v)) {
                    m.indices = base / fromUtf8(v);
                    m.layout = o.required("layout");
                }
                scene.meshes[words[1]] = m;
            } else if (command == "shader") {
                ShaderInfo s;
                s.file = base / fromUtf8(o.required("file"));
                o.take("vs", s.vertexEntry);
                o.take("ps", s.pixelEntry);
                o.choice("blend", s.blend, {"opaque", "alpha", "premultiplied", "additive"});
                o.choice("cull", s.cull, {"back", "front", "none"});
                s.depth = s.blend == "opaque" ? "write" : "test";
                o.choice("depth", s.depth, {"write", "test", "off"});
                string v;
                if (o.take("define", v))
                    for (const string& define : split(v, ",")) {
                        const size_t colon = define.find(':');
                        s.defines.emplace_back(define.substr(0, colon), colon == string::npos ? "1" : define.substr(colon + 1));
                    }
                scene.shaders[words[1]] = s;
            } else if (command == "draw") {
                DrawInfo d;
                d.line = number;
                d.shader = o.required("shader");
                d.mesh = o.required("mesh");
                d.position = parseTrack("0,0,0");
                d.rotation = parseTrack("0,0,0");
                d.scale = parseTrack("1,1,1");
                o.track("position", d.position, 3);
                o.track("rotation", d.rotation, 3);
                string v;
                if (o.take("scale", v)) {
                    d.scale = parseTrack(v);
                    for (Numbers& key : d.scale.keys) {
                        if (key.size() == 1) key = {key[0], key[0], key[0]};
                        if (key.size() != 3) fail("scale needs 1 or 3 numbers");
                    }
                }
                o.flag("billboard", d.billboard);
                bool shadow = false;
                if (o.entries.count("shadow")) { o.flag("shadow", shadow); d.castShadow = shadow; }
                o.integer("count", d.count, 1, 1000000);
                if (o.take("during", v)) {
                    const Numbers range = parseFixed(v, 2);
                    d.begin = range[0];
                    d.end = range[1];
                    if (d.end <= d.begin) fail("during=START,END needs END after START");
                }
                for (auto& [key, value] : o.entries) {
                    if (!value.empty() && value[0] == '@') d.textures[key] = value.substr(1);
                    else d.values[key] = parseTrack(value);
                }
                o.entries.clear();
                scene.draws.push_back(d);
            } else {
                fail("unknown command '" + command + "'");
            }
            o.done();
        } catch (const std::exception& e) {
            fail(toUtf8(file) + ":" + std::to_string(number) + ": " + e.what());
        }
    }
    return scene;
}

// ------------------------------------------------------------------------------------------------
// Meshes
// ------------------------------------------------------------------------------------------------

struct Attribute { string semantic; unsigned index, floats, offset; };

struct MeshData {
    vector<Attribute> layout;
    unsigned stride = 0;            // bytes
    vector<float> vertices;
    vector<unsigned> indices;
};

// "POSITION:3,NORMAL:3,TEXCOORD0:2" - 32-bit floats, tightly packed, in this order.
static void parseLayout(MeshData& mesh, const string& text)
{
    for (const string& item : split(text, ",")) {
        const vector<string> parts = split(item, ":");
        if (parts.size() != 2) fail("layout entries look like POSITION:3, found '" + item + "'");
        string name = parts[0];
        size_t digits = name.size();
        while (digits > 0 && isdigit(static_cast<unsigned char>(name[digits - 1]))) digits--;
        const unsigned index = digits < name.size() ? static_cast<unsigned>(parseNumber(name.substr(digits))) : 0;
        const float floats = parseNumber(parts[1]);
        if (digits == 0 || (floats != 1 && floats != 2 && floats != 3 && floats != 4)) fail("bad layout entry '" + item + "'");
        mesh.layout.push_back({name.substr(0, digits), index, static_cast<unsigned>(floats), mesh.stride});
        mesh.stride += static_cast<unsigned>(floats) * 4;
    }
}

struct StandardVertex { dx::XMFLOAT3 position, normal; dx::XMFLOAT2 uv; dx::XMFLOAT4 tangent, color; };
static const char* const STANDARD_LAYOUT = "POSITION:3,NORMAL:3,TEXCOORD0:2,TANGENT:4,COLOR:4";

static MeshData packStandard(vector<StandardVertex>& vertices, const vector<unsigned>& indices)
{
    using namespace DirectX;
    // Tangents point along increasing u. TANGENT.w holds the sign for the bitangent.
    vector<XMFLOAT3> sumU(vertices.size(), {0, 0, 0}), sumV(vertices.size(), {0, 0, 0});
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        const StandardVertex &a = vertices[indices[i]], &b = vertices[indices[i + 1]], &c = vertices[indices[i + 2]];
        const XMVECTOR e1 = XMLoadFloat3(&b.position) - XMLoadFloat3(&a.position);
        const XMVECTOR e2 = XMLoadFloat3(&c.position) - XMLoadFloat3(&a.position);
        const float u1 = b.uv.x - a.uv.x, v1 = b.uv.y - a.uv.y, u2 = c.uv.x - a.uv.x, v2 = c.uv.y - a.uv.y;
        const float area = u1 * v2 - u2 * v1;
        if (std::fabs(area) < 1e-12f) continue;
        for (int k = 0; k < 3; k++) {
            const unsigned n = indices[i + k];
            XMStoreFloat3(&sumU[n], XMLoadFloat3(&sumU[n]) + (e1 * v2 - e2 * v1) / area);
            XMStoreFloat3(&sumV[n], XMLoadFloat3(&sumV[n]) + (e2 * u1 - e1 * u2) / area);
        }
    }
    for (size_t i = 0; i < vertices.size(); i++) {
        const XMVECTOR n = XMLoadFloat3(&vertices[i].normal);
        XMVECTOR t = XMLoadFloat3(&sumU[i]);
        t = t - n * XMVector3Dot(n, t);
        if (XMVectorGetX(XMVector3LengthSq(t)) < 1e-12f) t = XMVector3Orthogonal(n);
        XMStoreFloat4(&vertices[i].tangent, XMVector3Normalize(t));
        vertices[i].tangent.w = XMVectorGetX(XMVector3Dot(XMVector3Cross(n, t), XMLoadFloat3(&sumV[i]))) < 0 ? -1.f : 1.f;
    }
    MeshData mesh;
    parseLayout(mesh, STANDARD_LAYOUT);
    mesh.vertices.resize(vertices.size() * sizeof(StandardVertex) / 4);
    if (!vertices.empty()) memcpy(mesh.vertices.data(), vertices.data(), vertices.size() * sizeof(StandardVertex));
    mesh.indices = indices;
    return mesh;
}

static MeshData loadObj(const fs::path& path)
{
    using namespace DirectX;
    vector<XMFLOAT3> positions, normals;
    vector<XMFLOAT4> colors;
    vector<XMFLOAT2> uvs;
    vector<StandardVertex> vertices;
    vector<unsigned> indices;
    vector<int> positionOf;         // source position of every output vertex, for generated normals
    std::map<std::array<int, 3>, unsigned> known;
    bool missingNormals = false;
    std::istringstream text(readFile(path));
    string line;
    for (int number = 1; std::getline(text, line); number++) {
        const string place = toUtf8(path) + ":" + std::to_string(number) + ": ";
        std::istringstream in(line.substr(0, line.find('#')));
        string kind;
        in >> kind;
        if (kind == "v") {
            XMFLOAT3 p{};
            XMFLOAT4 c{1, 1, 1, 1};
            if (!(in >> p.x >> p.y >> p.z)) fail(place + "bad vertex");
            float r, g, b;
            if (in >> r >> g >> b) c = {r, g, b, 1};
            positions.push_back(p);
            colors.push_back(c);
        } else if (kind == "vt") {
            XMFLOAT2 t{};
            if (!(in >> t.x)) fail(place + "bad texture coordinate");
            in >> t.y;
            uvs.push_back({t.x, 1 - t.y});  // OBJ counts v from the bottom, Direct3D from the top
        } else if (kind == "vn") {
            XMFLOAT3 n{};
            if (!(in >> n.x >> n.y >> n.z)) fail(place + "bad normal");
            XMStoreFloat3(&n, XMVector3Normalize(XMLoadFloat3(&n)));
            normals.push_back(n);
        } else if (kind == "f") {
            vector<unsigned> face;
            string corner;
            while (in >> corner) {
                const vector<string> parts = split(corner, "/");
                const std::array<size_t, 3> sizes = {positions.size(), uvs.size(), normals.size()};
                std::array<int, 3> key = {-1, -1, -1};
                for (size_t k = 0; k < 3 && k < parts.size(); k++) {
                    if (parts[k].empty()) continue;
                    char* end = nullptr;
                    const int n = static_cast<int>(strtol(parts[k].c_str(), &end, 10));
                    if (*end) fail(place + "bad face corner '" + corner + "'");
                    key[k] = n < 0 ? static_cast<int>(sizes[k]) + n : n - 1;
                    if (key[k] < 0 || key[k] >= static_cast<int>(sizes[k]))
                        fail(place + "index out of range in '" + corner + "'");
                }
                if (key[0] < 0) fail(place + "bad face");
                auto [it, isNew] = known.emplace(key, static_cast<unsigned>(vertices.size()));
                if (isNew) {
                    StandardVertex v{};
                    v.position = positions[key[0]];
                    v.color = colors[key[0]];
                    if (key[1] >= 0) v.uv = uvs[key[1]];
                    if (key[2] >= 0) v.normal = normals[key[2]]; else missingNormals = true;
                    vertices.push_back(v);
                    positionOf.push_back(key[2] >= 0 ? -1 : key[0]);
                }
                face.push_back(it->second);
            }
            if (face.size() < 3) fail(place + "a face needs at least 3 corners");
            for (size_t i = 2; i < face.size(); i++) indices.insert(indices.end(), {face[0], face[i - 1], face[i]});
        }
    }
    if (indices.empty()) fail(toUtf8(path) + " has no faces");
    if (missingNormals) {           // smooth normals, weighted by triangle area
        vector<XMFLOAT3> sum(positions.size(), {0, 0, 0});
        for (size_t i = 0; i < indices.size(); i += 3) {
            const XMVECTOR a = XMLoadFloat3(&vertices[indices[i]].position);
            const XMVECTOR n = XMVector3Cross(XMLoadFloat3(&vertices[indices[i + 1]].position) - a,
                                              XMLoadFloat3(&vertices[indices[i + 2]].position) - a);
            for (int k = 0; k < 3; k++) {
                const int p = positionOf[indices[i + k]];
                if (p >= 0) XMStoreFloat3(&sum[p], XMLoadFloat3(&sum[p]) + n);
            }
        }
        for (size_t i = 0; i < vertices.size(); i++)
            if (positionOf[i] >= 0) XMStoreFloat3(&vertices[i].normal, XMVector3Normalize(XMLoadFloat3(&sum[positionOf[i]])));
    }
    return packStandard(vertices, indices);
}

static MeshData loadRaw(const MeshInfo& info)
{
    MeshData mesh;
    parseLayout(mesh, info.layout);
    const string v = readBytes(info.file), i = readBytes(info.indices);
    if (v.empty() || v.size() % mesh.stride) fail(toUtf8(info.file) + ": size is not a multiple of the " + std::to_string(mesh.stride) + "-byte vertex");
    if (i.empty() || i.size() % 12) fail(toUtf8(info.indices) + ": expected 32-bit indices, three per triangle");
    mesh.vertices.resize(v.size() / 4);
    memcpy(mesh.vertices.data(), v.data(), v.size());
    mesh.indices.resize(i.size() / 4);
    memcpy(mesh.indices.data(), i.data(), i.size());
    const size_t count = v.size() / mesh.stride;
    for (unsigned n : mesh.indices) if (n >= count) fail(toUtf8(info.indices) + ": index " + std::to_string(n) + " is past the last vertex");
    return mesh;
}

// Built-in meshes, one unit across: quad (facing +z), plane (facing +y), cube, sphere.
static bool builtinMesh(const string& name, MeshData& out)
{
    using namespace DirectX;
    vector<StandardVertex> v;
    vector<unsigned> i;
    auto side = [&](XMFLOAT3 normal, XMFLOAT3 right, XMFLOAT3 up, float offset) {
        const unsigned first = static_cast<unsigned>(v.size());
        for (int k = 0; k < 4; k++) {
            const float x = (k & 1) - 0.5f, y = 0.5f - (k >> 1);
            StandardVertex s{};
            s.position = {right.x * x + up.x * y + normal.x * offset, right.y * x + up.y * y + normal.y * offset, right.z * x + up.z * y + normal.z * offset};
            s.normal = normal;
            s.uv = {x + 0.5f, 0.5f - y};
            s.color = {1, 1, 1, 1};
            v.push_back(s);
        }
        i.insert(i.end(), {first, first + 2, first + 1, first + 1, first + 2, first + 3});
    };
    if (name == "quad") side({0, 0, 1}, {1, 0, 0}, {0, 1, 0}, 0);
    else if (name == "plane") side({0, 1, 0}, {1, 0, 0}, {0, 0, -1}, 0);
    else if (name == "cube") {
        side({0, 0, 1}, {1, 0, 0}, {0, 1, 0}, 0.5f);
        side({0, 0, -1}, {-1, 0, 0}, {0, 1, 0}, 0.5f);
        side({1, 0, 0}, {0, 0, -1}, {0, 1, 0}, 0.5f);
        side({-1, 0, 0}, {0, 0, 1}, {0, 1, 0}, 0.5f);
        side({0, 1, 0}, {1, 0, 0}, {0, 0, -1}, 0.5f);
        side({0, -1, 0}, {1, 0, 0}, {0, 0, 1}, 0.5f);
    } else if (name == "sphere") {
        const unsigned slices = 96, stacks = 48;
        for (unsigned y = 0; y <= stacks; y++)
            for (unsigned x = 0; x <= slices; x++) {
                const float around = XM_2PI * x / slices, down = XM_PI * y / stacks;
                StandardVertex s{};
                s.normal = {std::sin(down) * std::sin(around), std::cos(down), std::sin(down) * std::cos(around)};
                s.position = {s.normal.x / 2, s.normal.y / 2, s.normal.z / 2};
                s.uv = {static_cast<float>(x) / slices, static_cast<float>(y) / stacks};
                s.color = {1, 1, 1, 1};
                v.push_back(s);
            }
        for (unsigned y = 0; y < stacks; y++)
            for (unsigned x = 0; x < slices; x++) {
                const unsigned a = y * (slices + 1) + x, b = a + slices + 1;
                i.insert(i.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
    } else return false;
    out = packStandard(v, i);
    return true;
}

// ------------------------------------------------------------------------------------------------
// Image files (Windows Imaging Component)
// ------------------------------------------------------------------------------------------------

struct Image { unsigned width = 0, height = 0; vector<unsigned char> rgba; };

class ImageFiles {
public:
    ImageFiles() { check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)), "starting the Windows Imaging Component"); }

    Image load(const fs::path& path) const
    {
        const string name = "reading image " + toUtf8(path);
        // Windows decodes a PNG that was cut off without an error and leaves the rest black, so look for its end chunk.
        const string bytes = readBytes(path);
        if (bytes.compare(0, 8, "\x89PNG\r\n\x1A\n") == 0 && bytes.rfind("IEND\xAE\x42\x60\x82") == string::npos) fail(name + ": the file is cut off");
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        check(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder), name);
        check(decoder->GetFrame(0, &frame), name);
        check(factory->CreateFormatConverter(&converter), name);
        check(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom), name);
        Image image;
        check(converter->GetSize(&image.width, &image.height), name);
        if (image.width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || image.height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION) fail(name + ": larger than 16384 pixels");
        image.rgba.resize(static_cast<size_t>(image.width) * image.height * 4);
        check(converter->CopyPixels(nullptr, image.width * 4, static_cast<UINT>(image.rgba.size()), image.rgba.data()), name);
        return image;
    }

    void savePng(const fs::path& path, const Image& image, bool alpha) const
    {
        const string name = "writing " + toUtf8(path);
        const unsigned channels = alpha ? 4 : 3;
        vector<unsigned char> pixels(static_cast<size_t>(image.width) * image.height * channels);
        for (size_t i = 0, n = pixels.size() / channels; i < n; i++) {  // PNG through WIC wants blue first
            const unsigned char* s = &image.rgba[i * 4];
            unsigned char* d = &pixels[i * channels];
            d[0] = s[2]; d[1] = s[1]; d[2] = s[0];
            if (alpha) d[3] = s[3];
        }
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapEncoder> encoder;
        ComPtr<IWICBitmapFrameEncode> frame;
        check(factory->CreateStream(&stream), name);
        check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), name);
        check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), name);
        check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), name);
        check(encoder->CreateNewFrame(&frame, nullptr), name);
        check(frame->Initialize(nullptr), name);
        check(frame->SetSize(image.width, image.height), name);
        WICPixelFormatGUID format = alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
        const WICPixelFormatGUID wanted = format;
        check(frame->SetPixelFormat(&format), name);
        if (format != wanted) fail(name + ": pixel format not accepted");
        check(frame->WritePixels(image.height, image.width * channels, static_cast<UINT>(pixels.size()), pixels.data()), name);
        check(frame->Commit(), name);
        check(encoder->Commit(), name);
    }

private:
    ComPtr<IWICImagingFactory> factory;
};

// ------------------------------------------------------------------------------------------------
// Shaders: compiled from source, parameters found by name through reflection
// ------------------------------------------------------------------------------------------------

// #include looks next to the including file first, then in the directories the user listed. Nowhere else.
class Includes : public ID3DInclude {
public:
    Includes(const fs::path& source, const vector<fs::path>& directories) : root(source.parent_path()), search(directories) {}

    HRESULT __stdcall Open(D3D_INCLUDE_TYPE, LPCSTR name, LPCVOID parent, LPCVOID* data, UINT* bytes) override
    {
        auto from = opened.find(parent);
        vector<fs::path> places = {from == opened.end() ? root : from->second.directory};
        places.insert(places.end(), search.begin(), search.end());
        for (const fs::path& place : places) {
            const fs::path path = place / fromUtf8(name);
            std::error_code ignored;
            if (!fs::is_regular_file(path, ignored)) continue;
            std::unique_ptr<string> text;
            try { text = std::make_unique<string>(readFile(path)); } catch (const std::exception&) { return E_FAIL; }
            *data = text->data();
            *bytes = static_cast<UINT>(text->size());
            opened[*data] = {path.parent_path(), std::move(text)};
            return S_OK;
        }
        return E_FAIL;              // the compiler reports the file name and line
    }
    HRESULT __stdcall Close(LPCVOID) override { return S_OK; }

private:
    struct File { fs::path directory; std::unique_ptr<string> text; };
    fs::path root;
    vector<fs::path> search;
    std::map<const void*, File> opened;
};

struct Variable { string name; unsigned offset, bytes, components; D3D_SHADER_VARIABLE_TYPE type; bool settable, used; vector<unsigned char> initial; };
struct ConstantBuffer { unsigned slot; vector<Variable> variables; vector<unsigned char> data; ComPtr<ID3D11Buffer> buffer; };
struct Resource { string name; unsigned slot; bool comparison; };
struct Stage {
    ComPtr<ID3DBlob> code;
    ComPtr<ID3D11ShaderReflection> reflection;
    vector<ConstantBuffer> constants;
    vector<Resource> textures, samplers;
};

static ComPtr<ID3DBlob> compile(const string& source, const fs::path& file, const string& entry, const char* profile,
                                const vector<std::pair<string, string>>& defines, ID3DInclude* includes)
{
    vector<D3D_SHADER_MACRO> macros;
    for (const auto& [key, value] : defines) macros.push_back({key.c_str(), value.c_str()});
    macros.push_back({nullptr, nullptr});
    ComPtr<ID3DBlob> code, messages;
    const string name = toUtf8(file.filename());
    const HRESULT hr = D3DCompile(source.data(), source.size(), name.c_str(), macros.data(), includes, entry.c_str(), profile,
                                  D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages);
    // The compiler puts the current directory in front of every file name, which is misleading. Drop it.
    string text;
    for (string line : split(messages ? static_cast<const char*>(messages->GetBufferPointer()) : "", "\n")) {
        const size_t folder = line.rfind('\\', line.find('('));
        if (line.size() > 2 && line[1] == ':' && folder != string::npos) line.erase(0, folder + 1);
        if (!line.empty()) text += line + "\n";
    }
    if (FAILED(hr)) fail("cannot compile " + entry + " in " + toUtf8(file) + "\n" + text);
    if (!text.empty()) fprintf(stderr, "%s", text.c_str());
    return code;
}

static Stage makeStage(ID3D11Device* device, ComPtr<ID3DBlob> code, const string& name)
{
    Stage stage;
    stage.code = code;
    check(D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&stage.reflection)), "reading back shader " + name);
    D3D11_SHADER_DESC shader;
    stage.reflection->GetDesc(&shader);
    for (UINT i = 0; i < shader.BoundResources; i++) {
        D3D11_SHADER_INPUT_BIND_DESC bound;
        stage.reflection->GetResourceBindingDesc(i, &bound);
        if (bound.Type == D3D_SIT_TEXTURE) {
            if (bound.BindCount != 1 || bound.Dimension != D3D_SRV_DIMENSION_TEXTURE2D) fail(name + ": '" + bound.Name + "' - only plain Texture2D is supported");
            stage.textures.push_back({bound.Name, bound.BindPoint, false});
        } else if (bound.Type == D3D_SIT_SAMPLER) {
            stage.samplers.push_back({bound.Name, bound.BindPoint, (bound.uFlags & D3D_SIF_COMPARISON_SAMPLER) != 0});
        } else if (bound.Type == D3D_SIT_CBUFFER) {
            ID3D11ShaderReflectionConstantBuffer* reflected = stage.reflection->GetConstantBufferByName(bound.Name);
            D3D11_SHADER_BUFFER_DESC desc;
            check(reflected->GetDesc(&desc), "reading back shader " + name);
            ConstantBuffer constants;
            constants.slot = bound.BindPoint;
            constants.data.resize((desc.Size + 15) / 16 * 16);
            for (UINT v = 0; v < desc.Variables; v++) {
                D3D11_SHADER_VARIABLE_DESC variable;
                D3D11_SHADER_TYPE_DESC type;
                reflected->GetVariableByIndex(v)->GetDesc(&variable);
                reflected->GetVariableByIndex(v)->GetType()->GetDesc(&type);
                // Constant buffers pad array elements and matrix columns to 16 bytes. Numbers from a scene can only
                // be copied straight into types without such gaps: scalars, vectors, float4x4 and arrays of float4.
                const bool settable = type.Class == D3D_SVC_SCALAR || type.Class == D3D_SVC_VECTOR
                                          ? type.Elements == 0 || type.Columns == 4
                                          : type.Class == D3D_SVC_MATRIX_COLUMNS && type.Rows == 4 && type.Columns == 4 && type.Elements == 0;
                Variable out = {variable.Name, variable.StartOffset, variable.Size, type.Rows * type.Columns * std::max(type.Elements, 1u), type.Type,
                                settable, (variable.uFlags & D3D_SVF_USED) != 0, {}};
                if (variable.DefaultValue) {
                    const auto* bytes = static_cast<const unsigned char*>(variable.DefaultValue);
                    out.initial.assign(bytes, bytes + variable.Size);
                }
                constants.variables.push_back(out);
            }
            const CD3D11_BUFFER_DESC bufferDesc(static_cast<UINT>(constants.data.size()), D3D11_BIND_CONSTANT_BUFFER);
            check(device->CreateBuffer(&bufferDesc, nullptr, &constants.buffer), "creating a constant buffer");
            stage.constants.push_back(std::move(constants));
        } else {
            fail(name + ": '" + bound.Name + "' - only constant buffers, Texture2D and samplers are supported");
        }
    }
    return stage;
}

// ------------------------------------------------------------------------------------------------
// Renderer
// ------------------------------------------------------------------------------------------------

struct Mesh { MeshData data; ComPtr<ID3D11Buffer> vertices, indices; };
struct Shader {
    Stage vertex, pixel;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> depth;
};
struct Target { unsigned width = 0, height = 0; ComPtr<ID3D11Texture2D> texture; ComPtr<ID3D11RenderTargetView> target; ComPtr<ID3D11ShaderResourceView> view; };
struct DepthTarget { ComPtr<ID3D11Texture2D> texture; ComPtr<ID3D11DepthStencilView> target; ComPtr<ID3D11ShaderResourceView> view; };

using Values = std::map<string, Numbers>;

class Renderer {
public:
    string adapterName;

    Renderer(const Scene& description, const ImageFiles& files, bool software) : scene(description)
    {
        const D3D_FEATURE_LEVEL wanted = D3D_FEATURE_LEVEL_11_0;
        check(D3D11CreateDevice(nullptr, software ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, &wanted, 1,
                                D3D11_SDK_VERSION, &device, nullptr, &context),
              software ? "starting the software renderer" : "starting Direct3D 11 on the graphics card (try --software)");
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC adapterDesc{};
        check(device.As(&dxgi), "finding the graphics card");
        check(dxgi->GetAdapter(&adapter), "finding the graphics card");
        adapter->GetDesc(&adapterDesc);
        adapterName = toUtf8(fs::path(adapterDesc.Description));

        for (const auto& [name, info] : scene.textures) {
            try {
                loadTexture(name, files.load(info.file), info.srgb);
            } catch (const std::exception& e) {
                fail("texture on line " + std::to_string(info.line) + ": " + e.what());
            }
        }
        if (!textures.count("white")) loadTexture("white", {1, 1, {255, 255, 255, 255}}, false);
        for (const DrawInfo& draw : scene.draws) prepareDraw(draw);
        for (const auto& [name, line] : scene.valueLines) if (!usedValues.count(name)) unusedName("set", line, name);
        for (const auto& [name, info] : scene.samplers) if (!usedSamplers.count(name)) unusedName("sampler", info.line, name);

        renderWidth = scene.width * scene.supersample;
        renderHeight = scene.height * scene.supersample;
        if (renderWidth > 16384 || renderHeight > 16384) fail("image size times supersample is above 16384 pixels");
        color = makeTarget(renderWidth, renderHeight, DXGI_FORMAT_R16G16B16A16_FLOAT);
        depth = makeDepth(renderWidth, renderHeight);
        depthCopy = makeDepth(renderWidth, renderHeight);
        shadow = makeDepth(std::max(scene.shadowPixels, 16u), std::max(scene.shadowPixels, 16u));
        preparePost();
    }

    Image render(unsigned frame)
    {
        const float seconds = frame / scene.fps;
        const float progress = scene.loop ? static_cast<float>(frame) / scene.frames : scene.frames > 1 ? static_cast<float>(frame) / (scene.frames - 1) : 0.f;
        const Values shared = frameValues(seconds, progress);
        Values shadowValues = shared;
        shadowValues["ViewProjection"] = shared.at("LightViewProjection");

        context->ClearDepthStencilView(shadow.target.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        if (scene.shadowPixels) {
            const CD3D11_VIEWPORT viewport(0.f, 0.f, static_cast<float>(scene.shadowPixels), static_cast<float>(scene.shadowPixels));
            unbindTextures();
            context->OMSetRenderTargets(0, nullptr, shadow.target.Get());
            context->RSSetViewports(1, &viewport);
            for (const DrawInfo& draw : scene.draws) {
                const ShaderInfo& info = scene.shaders.at(draw.shader);
                const bool casts = draw.castShadow < 0 ? info.blend == "opaque" && info.depth == "write" : draw.castShadow == 1;
                if (casts) submit(draw, shadowValues, seconds, progress, true);
            }
        }

        const Numbers clear = scene.background.at(progress);
        const float clearColor[4] = {scene.transparent ? 0 : clear[0], scene.transparent ? 0 : clear[1], scene.transparent ? 0 : clear[2], scene.transparent ? 0.f : 1.f};
        const CD3D11_VIEWPORT viewport(0.f, 0.f, static_cast<float>(renderWidth), static_cast<float>(renderHeight));
        unbindTextures();
        context->OMSetRenderTargets(1, color.target.GetAddressOf(), depth.target.Get());
        context->ClearRenderTargetView(color.target.Get(), clearColor);
        context->ClearDepthStencilView(depth.target.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        context->RSSetViewports(1, &viewport);
        for (const DrawInfo& draw : scene.draws) submit(draw, shared, seconds, progress, false);
        return finish();
    }

private:
    // ---- resources ----

    void loadTexture(const string& name, const Image& image, bool srgb)
    {
        CD3D11_TEXTURE2D_DESC desc(srgb ? DXGI_FORMAT_R8G8B8A8_UNORM_SRGB : DXGI_FORMAT_R8G8B8A8_UNORM, image.width, image.height, 1, 0,
                                   D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> texture;
        check(device->CreateTexture2D(&desc, nullptr, &texture), "creating texture " + name);
        context->UpdateSubresource(texture.Get(), 0, nullptr, image.rgba.data(), image.width * 4, 0);
        check(device->CreateShaderResourceView(texture.Get(), nullptr, &textures[name]), "creating texture " + name);
        context->GenerateMips(textures[name].Get());
    }

    Target makeTarget(unsigned width, unsigned height, DXGI_FORMAT format)
    {
        Target t;
        t.width = width;
        t.height = height;
        const CD3D11_TEXTURE2D_DESC desc(format, width, height, 1, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
        check(device->CreateTexture2D(&desc, nullptr, &t.texture), "creating a render target");
        check(device->CreateRenderTargetView(t.texture.Get(), nullptr, &t.target), "creating a render target");
        check(device->CreateShaderResourceView(t.texture.Get(), nullptr, &t.view), "creating a render target");
        return t;
    }

    DepthTarget makeDepth(unsigned width, unsigned height)
    {
        DepthTarget t;
        const CD3D11_TEXTURE2D_DESC desc(DXGI_FORMAT_R32_TYPELESS, width, height, 1, 1, D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
        const CD3D11_DEPTH_STENCIL_VIEW_DESC targetDesc(D3D11_DSV_DIMENSION_TEXTURE2D, DXGI_FORMAT_D32_FLOAT);
        const CD3D11_SHADER_RESOURCE_VIEW_DESC viewDesc(D3D11_SRV_DIMENSION_TEXTURE2D, DXGI_FORMAT_R32_FLOAT, 0, 1);
        check(device->CreateTexture2D(&desc, nullptr, &t.texture), "creating a depth buffer");
        check(device->CreateDepthStencilView(t.texture.Get(), &targetDesc, &t.target), "creating a depth buffer");
        check(device->CreateShaderResourceView(t.texture.Get(), &viewDesc, &t.view), "creating a depth buffer");
        return t;
    }

    void loadMesh(const string& name)
    {
        Mesh mesh;
        auto declared = scene.meshes.find(name);
        if (declared != scene.meshes.end()) mesh.data = declared->second.layout.empty() ? loadObj(declared->second.file) : loadRaw(declared->second);
        else if (!builtinMesh(name, mesh.data)) fail("mesh '" + name + "' is not defined");
        const CD3D11_BUFFER_DESC vertexDesc(static_cast<UINT>(mesh.data.vertices.size() * 4), D3D11_BIND_VERTEX_BUFFER);
        const CD3D11_BUFFER_DESC indexDesc(static_cast<UINT>(mesh.data.indices.size() * 4), D3D11_BIND_INDEX_BUFFER);
        const D3D11_SUBRESOURCE_DATA vertices = {mesh.data.vertices.data()}, indices = {mesh.data.indices.data()};
        check(device->CreateBuffer(&vertexDesc, &vertices, &mesh.vertices), "uploading mesh " + name);
        check(device->CreateBuffer(&indexDesc, &indices, &mesh.indices), "uploading mesh " + name);
        meshes[name] = std::move(mesh);
    }

    void loadShader(const string& name)
    {
        auto declared = scene.shaders.find(name);
        if (declared == scene.shaders.end()) fail("shader '" + name + "' is not defined");
        const ShaderInfo& info = declared->second;
        const string source = readFile(info.file), file = toUtf8(info.file);
        Includes includes(info.file, scene.includes);
        Shader shader;
        shader.vertex = makeStage(device.Get(), compile(source, info.file, info.vertexEntry, "vs_5_0", info.defines, &includes), file);
        shader.pixel = makeStage(device.Get(), compile(source, info.file, info.pixelEntry, "ps_5_0", info.defines, &includes), file);
        check(device->CreateVertexShader(shader.vertex.code->GetBufferPointer(), shader.vertex.code->GetBufferSize(), nullptr, &shader.vs), "creating shader " + name);
        check(device->CreatePixelShader(shader.pixel.code->GetBufferPointer(), shader.pixel.code->GetBufferSize(), nullptr, &shader.ps), "creating shader " + name);

        CD3D11_BLEND_DESC blend{CD3D11_DEFAULT()};
        auto& target = blend.RenderTarget[0];
        target.BlendEnable = info.blend != "opaque";
        target.SrcBlend = info.blend == "alpha" ? D3D11_BLEND_SRC_ALPHA : D3D11_BLEND_ONE;
        target.DestBlend = info.blend == "additive" ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
        target.SrcBlendAlpha = info.blend == "additive" ? D3D11_BLEND_ZERO : D3D11_BLEND_ONE;
        target.DestBlendAlpha = info.blend == "additive" ? D3D11_BLEND_ONE : D3D11_BLEND_INV_SRC_ALPHA;
        check(device->CreateBlendState(&blend, &shader.blend), "creating shader " + name);

        CD3D11_RASTERIZER_DESC raster{CD3D11_DEFAULT()};
        raster.FrontCounterClockwise = TRUE;
        raster.CullMode = info.cull == "none" ? D3D11_CULL_NONE : info.cull == "front" ? D3D11_CULL_FRONT : D3D11_CULL_BACK;
        check(device->CreateRasterizerState(&raster, &shader.raster), "creating shader " + name);

        CD3D11_DEPTH_STENCIL_DESC depthDesc{CD3D11_DEFAULT()};
        depthDesc.DepthEnable = info.depth != "off";
        depthDesc.DepthWriteMask = info.depth == "write" ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        depthDesc.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        check(device->CreateDepthStencilState(&depthDesc, &shader.depth), "creating shader " + name);
        shaders[name] = std::move(shader);
    }

    // Matches the vertex shader's inputs with the mesh by semantic, so any layout works.
    void makeInputLayout(const string& shaderName, const string& meshName)
    {
        const Stage& stage = shaders.at(shaderName).vertex;
        const MeshData& mesh = meshes.at(meshName).data;
        static const DXGI_FORMAT formats[] = {DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R32G32_FLOAT, DXGI_FORMAT_R32G32B32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT};
        D3D11_SHADER_DESC desc;
        stage.reflection->GetDesc(&desc);
        vector<D3D11_INPUT_ELEMENT_DESC> elements;
        for (UINT i = 0; i < desc.InputParameters; i++) {
            D3D11_SIGNATURE_PARAMETER_DESC input;
            stage.reflection->GetInputParameterDesc(i, &input);
            if (input.SystemValueType != D3D_NAME_UNDEFINED) continue;
            auto found = std::find_if(mesh.layout.begin(), mesh.layout.end(), [&](const Attribute& a) {
                return _stricmp(a.semantic.c_str(), input.SemanticName) == 0 && a.index == input.SemanticIndex;
            });
            if (found == mesh.layout.end())
                fail("shader '" + shaderName + "' reads " + input.SemanticName + std::to_string(input.SemanticIndex) + ", which mesh '" + meshName + "' does not have");
            elements.push_back({input.SemanticName, input.SemanticIndex, formats[found->floats - 1], 0, found->offset, D3D11_INPUT_PER_VERTEX_DATA, 0});
        }
        auto& layout = layouts[{shaderName, meshName}];
        if (!elements.empty())
            check(device->CreateInputLayout(elements.data(), static_cast<UINT>(elements.size()), stage.code->GetBufferPointer(), stage.code->GetBufferSize(), &layout),
                  "connecting mesh '" + meshName + "' to shader '" + shaderName + "'");
    }

    void prepareDraw(const DrawInfo& draw)
    {
        try {
            if (!shaders.count(draw.shader)) loadShader(draw.shader);
            if (!meshes.count(draw.mesh)) loadMesh(draw.mesh);
            if (!layouts.count({draw.shader, draw.mesh})) makeInputLayout(draw.shader, draw.mesh);

            // Name mistakes are the most common error in a scene, so check them before the first frame.
            const Shader& shader = shaders.at(draw.shader);
            const Values builtin = drawValues(draw, frameValues(0, 0), 0);
            std::set<string> knownValues, knownTextures;
            for (const Stage* stage : {&shader.vertex, &shader.pixel}) {
                for (const ConstantBuffer& constants : stage->constants)
                    for (const Variable& v : constants.variables) {
                        knownValues.insert(v.name);
                        usedValues.insert(v.name);
                        const bool given = draw.values.count(v.name) || scene.values.count(v.name) || builtin.count(v.name);
                        if (!given && v.used && v.initial.empty()) fail("shader parameter '" + v.name + "' has no value: add " + v.name + "=... to this draw, a 'set' line, or a default in the shader");
                    }
                for (const Resource& t : stage->textures) {
                    knownTextures.insert(t.name);
                    if (t.name == "ShadowMap" || t.name == "SceneDepth") continue;
                    auto given = draw.textures.find(t.name);
                    if (given == draw.textures.end()) fail("shader texture '" + t.name + "' is not set: add " + t.name + "=@NAME (or @white)");
                    if (!textures.count(given->second)) fail("texture '" + given->second + "' is not defined");
                }
                for (const Resource& s : stage->samplers) usedSamplers.insert(s.name);
            }
            for (const auto& item : draw.values) if (!knownValues.count(item.first)) unusedName(draw, item.first);
            for (const auto& item : draw.textures) if (!knownTextures.count(item.first)) unusedName(draw, item.first + "=@" + item.second);
        } catch (const std::exception& e) {
            fail("draw on line " + std::to_string(draw.line) + ": " + e.what());
        }
    }

    static void unusedName(const DrawInfo& draw, const string& name)
    {
        fprintf(stderr, "warning: draw on line %d: shader '%s' does not use '%s'\n", draw.line, draw.shader.c_str(), name.c_str());
    }
    static void unusedName(const char* command, int line, const string& name)
    {
        fprintf(stderr, "warning: %s on line %d: no shader uses '%s'\n", command, line, name.c_str());
    }

    // ---- values the tool provides to every shader ----

    // HLSL matrices are column-major by default; with these, write mul(ViewProjection, float4(position, 1)).
    static Numbers matrixValue(dx::FXMMATRIX m)
    {
        dx::XMFLOAT4X4 f;
        dx::XMStoreFloat4x4(&f, m);
        return Numbers(&f.m[0][0], &f.m[0][0] + 16);
    }
    static dx::XMVECTOR point(const Numbers& n) { return dx::XMVectorSet(n[0], n[1], n[2], 0); }

    Values frameValues(float seconds, float progress) const
    {
        using namespace DirectX;
        const Numbers eye = scene.eye.at(progress), target = scene.target.at(progress), light = scene.lightFrom.at(progress);
        auto lookAt = [](FXMVECTOR from, FXMVECTOR to) {
            const XMVECTOR direction = to - from;
            if (XMVectorGetX(XMVector3LengthSq(direction)) < 1e-10f) fail("camera or light is on top of its target");
            const bool vertical = std::fabs(XMVectorGetY(XMVector3Normalize(direction))) > 0.9999f;
            return XMMatrixLookAtRH(from, to, vertical ? XMVectorSet(0, 0, -1, 0) : XMVectorSet(0, 1, 0, 0));
        };
        const XMMATRIX view = lookAt(point(eye), point(target));
        const XMMATRIX projection = XMMatrixPerspectiveFovRH(XMConvertToRadians(std::clamp(scene.fov.at(progress)[0], 1.f, 170.f)),
                                                             static_cast<float>(scene.width) / scene.height, scene.nearPlane, scene.farPlane);
        const XMVECTOR towardLight = XMVector3Normalize(point(light));
        const XMVECTOR center = point(scene.shadowCenter);
        const float extent = scene.shadowExtent;
        const XMMATRIX lightView = lookAt(center + towardLight * extent, center) * XMMatrixOrthographicRH(extent, extent, 0, extent * 2);
        XMFLOAT3 direction;
        XMStoreFloat3(&direction, towardLight);

        Values v;
        for (const auto& [name, track] : scene.values) v[name] = track.at(progress);
        v["Time"] = {seconds};
        v["ClipProgress"] = {progress};
        v["View"] = matrixValue(view);
        v["Projection"] = matrixValue(projection);
        v["ViewProjection"] = matrixValue(view * projection);
        v["LightViewProjection"] = matrixValue(lightView);
        v["CameraPosition"] = eye;
        v["CameraRange"] = {scene.nearPlane, scene.farPlane};
        v["LightDirection"] = {direction.x, direction.y, direction.z};
        v["LightColor"] = scene.lightColor.at(progress);
        v["ShadowInfo"] = {static_cast<float>(std::max(scene.shadowPixels, 16u)), extent};
        const float w = static_cast<float>(scene.width * scene.supersample), h = static_cast<float>(scene.height * scene.supersample);
        v["RenderSize"] = {w, h, 1 / w, 1 / h};
        return v;
    }

    static Values drawValues(const DrawInfo& draw, const Values& shared, float progress)
    {
        using namespace DirectX;
        const Numbers t = draw.position.at(progress), r = draw.rotation.at(progress), s = draw.scale.at(progress);
        XMMATRIX rotation = XMMatrixRotationRollPitchYaw(XMConvertToRadians(r[0]), XMConvertToRadians(r[1]), XMConvertToRadians(r[2]));
        if (draw.billboard) {
            XMFLOAT4X4 view;
            memcpy(&view, shared.at("View").data(), sizeof view);
            view._41 = view._42 = view._43 = 0;
            rotation = rotation * XMMatrixTranspose(XMLoadFloat4x4(&view));
        }
        const XMMATRIX world = XMMatrixScaling(s[0], s[1], s[2]) * rotation * XMMatrixTranslation(t[0], t[1], t[2]);
        // Direction of the inverse transpose, multiplied by the determinant so that a flat scale such as 5,0,5 works.
        const float side = s[0] * s[1] * s[2] < 0 ? -1.f : 1.f;
        const XMMATRIX normal = XMMatrixScaling(s[1] * s[2] * side, s[0] * s[2] * side, s[0] * s[1] * side) * rotation;
        Values v = shared;
        v["World"] = matrixValue(world);
        v["NormalMatrix"] = matrixValue(normal);
        v["Progress"] = {progress};
        for (const auto& [name, track] : draw.values) v[name] = track.at(progress);
        return v;
    }

    // ---- drawing ----

    void unbindTextures()
    {
        ID3D11ShaderResourceView* none[D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT] = {};
        context->VSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, none);
        context->PSSetShaderResources(0, D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT, none);
    }

    ID3D11SamplerState* sampler(const Resource& resource)
    {
        ComPtr<ID3D11SamplerState>& state = samplers[{resource.name, resource.comparison}];
        if (!state) {
            auto declared = scene.samplers.find(resource.name);
            const SamplerInfo info = declared == scene.samplers.end() ? SamplerInfo{} : declared->second;
            CD3D11_SAMPLER_DESC desc{CD3D11_DEFAULT()};
            desc.Filter = info.filter == "point" ? D3D11_FILTER_MIN_MAG_MIP_POINT : info.filter == "linear" ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_ANISOTROPIC;
            desc.MaxAnisotropy = 16;
            desc.AddressU = desc.AddressV = desc.AddressW = info.wrap == "clamp" ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
            if (resource.comparison) {      // shadow lookups: 1 where the surface is in front of the stored depth
                desc.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
                desc.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
                desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
                std::fill_n(desc.BorderColor, 4, 1.f);
            }
            check(device->CreateSamplerState(&desc, &state), "creating sampler " + resource.name);
        }
        return state.Get();
    }

    static void store(ConstantBuffer& constants, const Variable& variable, const Numbers& value)
    {
        if (!variable.settable) fail("shader parameter '" + variable.name + "' has a type that cannot be set; use a scalar, a vector, float4x4 or an array of float4");
        if (value.size() != variable.components)
            fail("shader parameter '" + variable.name + "' takes " + std::to_string(variable.components) + " number(s), got " + std::to_string(value.size()));
        for (size_t i = 0; i < value.size(); i++) {
            unsigned char* out = &constants.data[variable.offset + i * 4];
            if (variable.type == D3D_SVT_FLOAT) memcpy(out, &value[i], 4);
            else { const int whole = static_cast<int>(value[i]); memcpy(out, &whole, 4); }
        }
    }

    void bindStage(Stage& stage, const DrawInfo& draw, const Values& values, bool vertexStage, bool shadowPass)
    {
        for (ConstantBuffer& constants : stage.constants) {
            for (const Variable& variable : constants.variables) {
                auto value = values.find(variable.name);
                if (value != values.end()) store(constants, variable, value->second);
                else if (!variable.initial.empty()) memcpy(&constants.data[variable.offset], variable.initial.data(), variable.initial.size());
            }
            context->UpdateSubresource(constants.buffer.Get(), 0, nullptr, constants.data.data(), 0, 0);
            if (vertexStage) context->VSSetConstantBuffers(constants.slot, 1, constants.buffer.GetAddressOf());
            else context->PSSetConstantBuffers(constants.slot, 1, constants.buffer.GetAddressOf());
        }
        for (const Resource& resource : stage.textures) {
            ID3D11ShaderResourceView* view = nullptr;
            if (resource.name == "ShadowMap") view = shadowPass ? textures.at("white").Get() : shadow.view.Get();
            else if (resource.name == "SceneDepth") {
                context->CopyResource(depthCopy.texture.Get(), depth.texture.Get());
                view = depthCopy.view.Get();
            } else view = textures.at(draw.textures.at(resource.name)).Get();
            if (vertexStage) context->VSSetShaderResources(resource.slot, 1, &view);
            else context->PSSetShaderResources(resource.slot, 1, &view);
        }
        for (const Resource& resource : stage.samplers) {
            ID3D11SamplerState* state = sampler(resource);
            if (vertexStage) context->VSSetSamplers(resource.slot, 1, &state);
            else context->PSSetSamplers(resource.slot, 1, &state);
        }
    }

    void submit(const DrawInfo& draw, const Values& shared, float seconds, float clipProgress, bool shadowPass)
    {
        float progress = clipProgress;
        if (draw.end > draw.begin) {
            if (seconds < draw.begin || seconds > draw.end) return;
            progress = (seconds - draw.begin) / (draw.end - draw.begin);
        }
        Shader& shader = shaders.at(draw.shader);
        const Mesh& mesh = meshes.at(draw.mesh);
        const Values values = drawValues(draw, shared, progress);
        const UINT stride = mesh.data.stride, offset = 0;
        context->IASetInputLayout(layouts.at({draw.shader, draw.mesh}).Get());
        context->IASetVertexBuffers(0, 1, mesh.vertices.GetAddressOf(), &stride, &offset);
        context->IASetIndexBuffer(mesh.indices.Get(), DXGI_FORMAT_R32_UINT, 0);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->RSSetState(shadowPass ? shadowRaster() : shader.raster.Get());
        context->OMSetDepthStencilState(shadowPass ? nullptr : shader.depth.Get(), 0);
        context->OMSetBlendState(shadowPass ? nullptr : shader.blend.Get(), nullptr, 0xFFFFFFFF);
        context->VSSetShader(shader.vs.Get(), nullptr, 0);
        context->PSSetShader(shadowPass ? nullptr : shader.ps.Get(), nullptr, 0);
        try {
            bindStage(shader.vertex, draw, values, true, shadowPass);
            if (!shadowPass) bindStage(shader.pixel, draw, values, false, false);
        } catch (const std::exception& e) {
            fail("draw on line " + std::to_string(draw.line) + ": " + e.what());
        }
        context->DrawIndexedInstanced(static_cast<UINT>(mesh.data.indices.size()), draw.count, 0, 0, 0);
    }

    ID3D11RasterizerState* shadowRaster()
    {
        if (!shadowState) {
            CD3D11_RASTERIZER_DESC desc{CD3D11_DEFAULT()};
            desc.CullMode = D3D11_CULL_NONE;
            desc.DepthClipEnable = FALSE;       // casters in front of the shadow box still count
            desc.SlopeScaledDepthBias = 1.5f;
            check(device->CreateRasterizerState(&desc, &shadowState), "creating the shadow pass");
        }
        return shadowState.Get();
    }

    // ---- post processing: average the supersamples, bloom, tone map, write 8-bit sRGB ----

    struct PostConstants { float sourceTexel[2]; float exposure, bloom, threshold, saturation, vignette, tonemap; unsigned supersample, transparent; float padding[2]; };

    void preparePost()
    {
        const string source = POST_SHADER;
        auto vertex = compile(source, "post", "FullScreen", "vs_5_0", {}, nullptr);
        check(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &postVertex), "creating the post pass");
        for (const char* entry : {"Resolve", "BloomDown", "BloomUp", "Finish"}) {
            auto pixel = compile(source, "post", entry, "ps_5_0", {}, nullptr);
            check(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &postPixel[entry]), "creating the post pass");
        }
        const CD3D11_BUFFER_DESC constants(sizeof(PostConstants), D3D11_BIND_CONSTANT_BUFFER);
        check(device->CreateBuffer(&constants, nullptr, &postConstants), "creating the post pass");
        CD3D11_SAMPLER_DESC linear{CD3D11_DEFAULT()};
        check(device->CreateSamplerState(&linear, &postSampler), "creating the post pass");
        CD3D11_BLEND_DESC add{CD3D11_DEFAULT()};
        add.RenderTarget[0].BlendEnable = TRUE;
        add.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        check(device->CreateBlendState(&add, &postAdd), "creating the post pass");

        resolved = makeTarget(scene.width, scene.height, DXGI_FORMAT_R16G16B16A16_FLOAT);
        output = makeTarget(scene.width, scene.height, DXGI_FORMAT_R8G8B8A8_UNORM);
        CD3D11_TEXTURE2D_DESC readable(DXGI_FORMAT_R8G8B8A8_UNORM, scene.width, scene.height, 1, 1, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
        check(device->CreateTexture2D(&readable, nullptr, &staging), "creating the read-back image");
        if (scene.post.at("bloom") > 0 && !scene.transparent)
            for (unsigned w = scene.width / 2, h = scene.height / 2; w >= 8 && h >= 8 && bloom.size() < 7; w /= 2, h /= 2)
                bloom.push_back(makeTarget(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT));
    }

    void postPass(const char* entry, const Target& source, const Target* second, const Target& destination, bool add = false)
    {
        PostConstants c{};
        c.sourceTexel[0] = 1.f / source.width;
        c.sourceTexel[1] = 1.f / source.height;
        c.exposure = scene.post.at("exposure");
        c.bloom = bloom.empty() ? 0 : scene.post.at("bloom") / bloom.size();
        c.threshold = &source == &resolved ? scene.post.at("threshold") : 0;
        c.saturation = scene.post.at("saturation");
        c.vignette = scene.post.at("vignette");
        c.tonemap = scene.tonemap == "aces" ? 1.f : 0.f;
        c.supersample = scene.supersample;
        c.transparent = scene.transparent;
        context->UpdateSubresource(postConstants.Get(), 0, nullptr, &c, 0, 0);
        const CD3D11_VIEWPORT viewport(0.f, 0.f, static_cast<float>(destination.width), static_cast<float>(destination.height));
        unbindTextures();
        context->OMSetRenderTargets(1, destination.target.GetAddressOf(), nullptr);
        context->OMSetBlendState(add ? postAdd.Get() : nullptr, nullptr, 0xFFFFFFFF);
        context->OMSetDepthStencilState(nullptr, 0);
        context->RSSetState(nullptr);
        context->RSSetViewports(1, &viewport);
        ID3D11ShaderResourceView* views[2] = {source.view.Get(), second ? second->view.Get() : nullptr};
        context->PSSetShaderResources(0, 2, views);
        context->PSSetSamplers(0, 1, postSampler.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, postConstants.GetAddressOf());
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(postVertex.Get(), nullptr, 0);
        context->PSSetShader(postPixel.at(entry).Get(), nullptr, 0);
        context->Draw(3, 0);
    }

    Image finish()
    {
        postPass("Resolve", color, nullptr, resolved);
        for (size_t i = 0; i < bloom.size(); i++) postPass("BloomDown", i ? bloom[i - 1] : resolved, nullptr, bloom[i]);
        for (size_t i = bloom.size(); i-- > 1;) postPass("BloomUp", bloom[i], nullptr, bloom[i - 1], true);
        postPass("Finish", resolved, bloom.empty() ? nullptr : &bloom[0], output);
        context->CopyResource(staging.Get(), output.texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped;
        check(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "reading the picture back");
        Image image{scene.width, scene.height, vector<unsigned char>(static_cast<size_t>(scene.width) * scene.height * 4)};
        for (unsigned y = 0; y < scene.height; y++)
            memcpy(&image.rgba[static_cast<size_t>(y) * scene.width * 4], static_cast<const char*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, static_cast<size_t>(scene.width) * 4);
        context->Unmap(staging.Get(), 0);
        return image;
    }

    const Scene& scene;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::map<string, ComPtr<ID3D11ShaderResourceView>> textures;
    std::map<string, Mesh> meshes;
    std::map<string, Shader> shaders;
    std::map<std::pair<string, string>, ComPtr<ID3D11InputLayout>> layouts;
    std::map<std::pair<string, bool>, ComPtr<ID3D11SamplerState>> samplers;
    std::set<string> usedValues, usedSamplers;      // names that occur in the shaders of any draw
    ComPtr<ID3D11RasterizerState> shadowState;
    unsigned renderWidth = 0, renderHeight = 0;
    Target color, resolved, output;
    DepthTarget depth, depthCopy, shadow;
    vector<Target> bloom;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11VertexShader> postVertex;
    std::map<string, ComPtr<ID3D11PixelShader>> postPixel;
    ComPtr<ID3D11Buffer> postConstants;
    ComPtr<ID3D11SamplerState> postSampler;
    ComPtr<ID3D11BlendState> postAdd;
};

// ------------------------------------------------------------------------------------------------
// Command line
// ------------------------------------------------------------------------------------------------

static const char* const USAGE =
    "hlslshot SCENE.txt -o OUTPUT.png [options]\n"
    "\n"
    "  -o FILE         output file. A clip writes OUTPUT_0000.png, OUTPUT_0001.png, ...\n"
    "  --frame N       render only frame N (counted from 0) to OUTPUT.png\n"
    "  --sheet COLUMNS put all frames of the clip into one image, left to right, top to bottom\n"
    "  --software      use the CPU renderer that comes with Windows instead of the graphics card\n";

static int run(int argc, wchar_t** argv)
{
    fs::path sceneFile, output;
    int only = -1, columns = 0;
    bool software = false;
    for (int i = 1; i < argc; i++) {
        const std::wstring a = argv[i];
        auto next = [&]() -> std::wstring { if (++i >= argc) fail(toUtf8(a) + " needs a value"); return argv[i]; };
        auto whole = [&](int low) {
            const std::wstring text = next();
            wchar_t* end = nullptr;
            const long n = wcstol(text.c_str(), &end, 10);
            if (text.empty() || *end || n < low || n > 100000) fail("bad number after " + toUtf8(a));
            return static_cast<int>(n);
        };
        if (a == L"-h" || a == L"--help") { printf("%s", USAGE); return 0; }
        else if (a == L"-o") output = next();
        else if (a == L"--frame") only = whole(0);
        else if (a == L"--sheet") columns = whole(1);
        else if (a == L"--software") software = true;
        else if (sceneFile.empty() && a[0] != L'-') sceneFile = a;
        else fail("unknown argument " + toUtf8(a) + "\n\n" + USAGE);
    }
    if (sceneFile.empty() || output.empty()) { fprintf(stderr, "%s", USAGE); return 1; }

    const auto start = std::chrono::steady_clock::now();
    const Scene scene = parseScene(sceneFile);
    if (only >= static_cast<int>(scene.frames)) fail("the clip has only " + std::to_string(scene.frames) + " frame(s)");
    if (columns && only >= 0) fail("use either --frame or --sheet");
    if (!output.parent_path().empty()) fs::create_directories(output.parent_path());

    check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "starting COM");
    const ImageFiles files;
    Renderer renderer(scene, files, software);

    const unsigned first = only >= 0 ? only : 0, last = only >= 0 ? only + 1 : scene.frames;
    Image sheet;
    if (columns) {
        const unsigned rows = (scene.frames + columns - 1) / columns;
        const unsigned long long w = 1ull * scene.width * columns, h = 1ull * scene.height * rows;
        if (w > 16384 || h > 16384) fail("the sheet would be larger than 16384 pixels");
        sheet.width = static_cast<unsigned>(w);
        sheet.height = static_cast<unsigned>(h);
        sheet.rgba.resize(static_cast<size_t>(w * h * 4));
    }
    for (unsigned frame = first; frame < last; frame++) {
        const Image image = renderer.render(frame);
        if (columns) {
            const size_t x = static_cast<size_t>(frame % columns) * scene.width, y = static_cast<size_t>(frame / columns) * scene.height;
            for (unsigned row = 0; row < scene.height; row++)
                memcpy(&sheet.rgba[((y + row) * sheet.width + x) * 4], &image.rgba[static_cast<size_t>(row) * scene.width * 4], static_cast<size_t>(scene.width) * 4);
        } else {
            fs::path file = output;
            if (last - first > 1) {
                char number[16];
                snprintf(number, sizeof number, "_%04u", frame);
                file.replace_filename(output.stem().wstring() + fs::path(number).wstring() + output.extension().wstring());
            }
            files.savePng(file, image, scene.transparent);
        }
    }
    if (columns) files.savePng(output, sheet, scene.transparent);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    printf("%u frame(s), %ux%u, %.2f s, %s\n", last - first, scene.width, scene.height, seconds, renderer.adapterName.c_str());
    return 0;
}

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    try {
        return run(argc, argv);
    } catch (const std::exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
