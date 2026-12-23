#include "fast/Grass.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string_view>
#include <tuple>
#include <unordered_map>

namespace Fast {
namespace {

constexpr float kCellSize = 250.0f;
constexpr uint32_t kMostPixels = 4096;      // along a side of a picture
constexpr uint32_t kMostCorners = 100000;   // in one plant
constexpr uint32_t kMostTriangles = 400000; // of painted ground
constexpr float kMostDensity = 1000.0f;
constexpr size_t kMostDrawn = 12000000; // corners in a frame; beyond it GrassField::swapReach and the rest go down
constexpr float kFullAtLeast = 250.0f, kFullAtMost = 6000.0f; // GrassField::fullUpTo
constexpr float kFarAtLeast = 1500.0f; // far shapes are flat: nearer than this it would show, above all from above
constexpr size_t kMostGrown = 40000;   // plants in a frame, once the first view is filled
constexpr float kFurther = 2.0f;       // how many times further plants with a simpler shape for far away grow
constexpr float kForget = 1500.0f;     // how far past the last plant a cell is kept

static_assert(sizeof(GrassGroundCorner) == 24 && sizeof(GrassGround) == 76);

class GrassReader {
  public:
    explicit GrassReader(const std::vector<uint8_t>& data) : mData(data) {
    }
    template <typename T> T Read() {
        T value{};
        Copy(&value, 1);
        return value;
    }
    template <typename T> bool Copy(T* to, size_t count) {
        if (!mOk || count > (mData.size() - mOffset) / sizeof(T)) {
            mOk = false;
            return false;
        }
        std::memcpy(to, mData.data() + mOffset, count * sizeof(T));
        mOffset += count * sizeof(T);
        return true;
    }
    template <typename T> bool Append(std::vector<T>& to, size_t count) {
        if (!mOk || count > (mData.size() - mOffset) / sizeof(T)) {
            mOk = false;
            return false;
        }
        to.resize(to.size() + count);
        return Copy(to.data() + to.size() - count, count);
    }
    // The next bytes, without reading past them; empty when there aren't as many.
    std::string_view Peek(size_t count) const {
        return count > mData.size() - mOffset ? std::string_view() : std::string_view((const char*)&mData[mOffset], count);
    }
    void Skip(size_t count) {
        mOffset += std::min(count, mData.size() - mOffset);
    }
    bool Ok() const {
        return mOk;
    }

  private:
    const std::vector<uint8_t>& mData;
    size_t mOffset = 0;
    bool mOk = true;
};

bool Usable(const float* values, size_t count) {
    return std::all_of(values, values + count, [](float v) { return std::fabs(v) < 1e6f; });
}

// What the plant looks like from afar, from a few points on each of its triangles. The tops count for more: they're
// what shows above the other plants.
static void LookOf(const GrassField& field, const GrassShape& shape, float out[3], float* sideOut, float* aboveOut);

void LookFromAfar(const GrassField& field, GrassPlant& plant) {
    plant.side = plant.above = 0.0f;
    LookOf(field, plant.shape, plant.color, &plant.side, &plant.above);
    for (int c = 0; c < 3; c++) {
        plant.farMatch[c] = 1.0f;
    }
    if (plant.farShape.count > 0) {
        float distant[3];
        LookOf(field, plant.farShape, distant, nullptr, nullptr);
        for (int c = 0; c < 3; c++) {
            plant.farMatch[c] = distant[c] > 0.01f ? std::clamp(plant.color[c] / distant[c], 0.4f, 2.5f) : 1.0f;
        }
    }
}

static void LookOf(const GrassField& field, const GrassShape& shape, float out[3], float* sideOut, float* aboveOut) {
    constexpr float kPoints[7][3] = { { 0.333f, 0.333f, 0.334f }, { 0.6f, 0.2f, 0.2f },   { 0.2f, 0.6f, 0.2f },
                                      { 0.2f, 0.2f, 0.6f },       { 0.45f, 0.45f, 0.1f }, { 0.45f, 0.1f, 0.45f },
                                      { 0.1f, 0.45f, 0.45f } };
    const GrassPicture* picture = shape.picture >= 0 ? &field.pictures[shape.picture] : nullptr;
    float total = 0.0f, sum[3] = {};
    for (uint32_t i = 0; i < shape.count; i += 3) {
        const uint32_t* corner = &field.corners[shape.first + i];
        const GrassVertex v[3] = { field.vertices[corner[0]], field.vertices[corner[1]], field.vertices[corner[2]] };
        float u[3], w[3];
        for (int a = 0; a < 3; a++) {
            u[a] = v[1].pos[a] - v[0].pos[a];
            w[a] = v[2].pos[a] - v[0].pos[a];
        }
        const float across[3] = { u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0] };
        const float side = std::hypot(across[0], across[2]) * 0.5f * 0.6366f; // turned any way round
        const float above = std::fabs(across[1]) * 0.5f;
        for (const auto& part : kPoints) {
            const auto at = [&](auto get) { return get(v[0]) * part[0] + get(v[1]) * part[1] + get(v[2]) * part[2]; };
            float color[3];
            for (int c = 0; c < 3; c++) {
                color[c] = at([c](const GrassVertex& k) { return k.color[c] / 255.0f; });
            }
            if (picture != nullptr) {
                const float x = at([](const GrassVertex& k) { return k.uv[0]; });
                const float y = at([](const GrassVertex& k) { return k.uv[1]; });
                const uint32_t px = std::min((uint32_t)((x - std::floor(x)) * picture->width), picture->width - 1);
                const uint32_t py = std::min((uint32_t)((y - std::floor(y)) * picture->height), picture->height - 1);
                const uint8_t* pixel = &picture->rgba[((size_t)py * picture->width + px) * 4];
                if (pixel[3] < 128) {
                    continue;
                }
                for (int c = 0; c < 3; c++) {
                    color[c] *= pixel[c] / 255.0f;
                }
            }
            if (sideOut != nullptr) {
                *sideOut += side / 7.0f;
                *aboveOut += above / 7.0f;
            }
            const float height = at([](const GrassVertex& k) { return k.height; });
            const float weight = (side + above) * (0.1f + height);
            total += weight;
            for (int c = 0; c < 3; c++) {
                sum[c] += color[c] * weight;
            }
        }
    }
    for (int c = 0; c < 3; c++) {
        out[c] = total > 0.0f ? sum[c] / total : 0.0f;
    }
}

// The index of the next picture, -1 without one.
bool ReadPicture(GrassField& field, GrassReader& in, int32_t& index) {
    index = -1;
    const uint32_t width = in.Read<uint32_t>(), height = in.Read<uint32_t>();
    if (width > kMostPixels || height > kMostPixels) {
        return false;
    }
    if (width > 0 && height > 0) {
        index = (int32_t)field.pictures.size();
        GrassPicture picture = { width, height, {} };
        in.Append(picture.rgba, (size_t)width * height * 4);
        field.pictures.push_back(std::move(picture));
    }
    return in.Ok();
}

constexpr size_t kVertexBytes = 24; // in the file: position, colour, uv

// The corners of a shape, how tall it is and how far it reaches.
bool ReadShape(GrassField& field, GrassReader& in, float sway, GrassShape& shape, float& top, float& reach) {
    shape.first = (uint32_t)field.corners.size();
    const uint32_t firstVertex = (uint32_t)field.vertices.size();
    std::unordered_map<std::string_view, uint32_t> known; // the bytes of a vertex in the file, and which one it is
    shape.count = in.Read<uint32_t>();
    if (!in.Ok() || shape.count == 0 || shape.count % 3 != 0 || shape.count > kMostCorners) {
        return false;
    }
    top = 1e-3f;
    reach = 0.0f;
    for (uint32_t i = 0; i < shape.count; i++) {
        const auto [same, isNew] = known.try_emplace(in.Peek(kVertexBytes), (uint32_t)field.vertices.size());
        field.corners.push_back(same->second);
        if (!isNew) {
            in.Skip(kVertexBytes);
            continue;
        }
        GrassVertex vertex = {};
        in.Copy(vertex.pos, 3);
        in.Copy(vertex.color, 4);
        in.Copy(vertex.uv, 2);
        if (!in.Ok() || !Usable(vertex.pos, 3) || !Usable(vertex.uv, 2)) {
            return false;
        }
        vertex.color[3] = (uint8_t)(vertex.color[3] * sway);
        top = std::max(top, vertex.pos[1]);
        reach = std::max({ reach, std::hypot(vertex.pos[0], vertex.pos[2]), -vertex.pos[1] });
        field.vertices.push_back(vertex);
    }
    for (size_t i = firstVertex; i < field.vertices.size(); i++) {
        field.vertices[i].height = std::clamp(field.vertices[i].pos[1] / top, 0.0f, 1.0f);
    }
    return true;
}

constexpr uint32_t kSharedVersion = 9; // from here on, the file has no ground, only where on the game's it is
constexpr uint32_t kMostFiles = 10000, kLongestPath = 1000;
constexpr float kWeakNormal = 0.1f; // a shorter one says nothing: the ground's shape is used (core/grass.py too)

using GameFiles = std::vector<std::vector<GrassGameVertex>>;

// The same as core/grass.py's POINT, SHARED_CORNER and SHARED_TRIANGLE.
struct SharedPoint {
    uint16_t file, vertices[3];
    float share[2]; // how much of the second and the third vertex
    uint32_t light;
};
struct SharedCorner {
    uint32_t point;
    uint8_t tint[3], height, where, unused[3];
};
struct SharedTriangle {
    uint32_t id;
    SharedCorner corners[3];
};
static_assert(sizeof(SharedPoint) == 20 && sizeof(SharedTriangle) == 40);

bool ReadGameFiles(GrassReader& in, const GrassGameVertices& gameVertices, GameFiles& files) {
    const uint32_t count = in.Read<uint32_t>();
    if (!in.Ok() || count > kMostFiles) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t length = in.Read<uint32_t>();
        std::vector<char> path;
        if (!in.Ok() || length > kLongestPath || !in.Append(path, length)) {
            return false;
        }
        files.push_back(gameVertices(std::string(path.begin(), path.end())));
    }
    return true;
}

bool Normalize(float v[3], float shortest) {
    const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (!(length > shortest)) {
        return false;
    }
    for (int a = 0; a < 3; a++) {
        v[a] /= length;
    }
    return true;
}

// Where a point is on the game's ground. False when that ground isn't there.
bool OnGameGround(const GameFiles& files, const SharedPoint& point, GrassGroundCorner& corner) {
    if (point.file >= files.size() || !Usable(point.share, 2)) {
        return false;
    }
    const std::vector<GrassGameVertex>& vertices = files[point.file];
    const GrassGameVertex* v[3];
    for (int k = 0; k < 3; k++) {
        if (point.vertices[k] >= vertices.size()) {
            return false;
        }
        v[k] = &vertices[point.vertices[k]];
    }
    const float shares[3] = { 1.0f - point.share[0] - point.share[1], point.share[0], point.share[1] };
    float normal[3] = {}, one[3], two[3];
    for (int a = 0; a < 3; a++) {
        corner.pos[a] = shares[0] * v[0]->pos[a] + shares[1] * v[1]->pos[a] + shares[2] * v[2]->pos[a];
        normal[a] = shares[0] * v[0]->normal[a] + shares[1] * v[1]->normal[a] + shares[2] * v[2]->normal[a];
        one[a] = v[1]->pos[a] - v[0]->pos[a];
        two[a] = v[2]->pos[a] - v[0]->pos[a];
    }
    if (!point.light || !Normalize(normal, kWeakNormal)) {
        for (int a = 0; a < 3; a++) {
            normal[a] = one[(a + 1) % 3] * two[(a + 2) % 3] - one[(a + 2) % 3] * two[(a + 1) % 3];
        }
        if (!Normalize(normal, 0.0f)) {
            return false;
        }
        if (normal[1] < 0.0f) { // grass only grows on ground, whose top is what counts
            for (float& part : normal) {
                part = -part;
            }
        }
    }
    for (int a = 0; a < 3; a++) {
        corner.normal[a] = (int8_t)std::lround(std::clamp(normal[a], -1.0f, 1.0f) * 127.0f);
    }
    corner.light = point.light ? 255 : 0;
    return true;
}

// The painted ground, laid on the game's. Triangles whose ground isn't there are left out.
bool ReadSharedGround(GrassReader& in, const GameFiles& files, size_t most, std::vector<GrassGround>& ground) {
    uint8_t color[4] = {};
    in.Copy(color, 4);
    const uint32_t pointCount = in.Read<uint32_t>();
    std::vector<SharedPoint> points;
    if (!in.Ok() || pointCount > 3 * kMostTriangles || !in.Append(points, pointCount)) {
        return false;
    }
    const uint32_t triangleCount = in.Read<uint32_t>();
    std::vector<SharedTriangle> triangles;
    if (!in.Ok() || triangleCount > most || !in.Append(triangles, triangleCount)) {
        return false;
    }
    std::vector<GrassGroundCorner> placed(points.size());
    std::vector<bool> there(points.size());
    for (size_t i = 0; i < points.size(); i++) {
        there[i] = OnGameGround(files, points[i], placed[i]);
        std::copy_n(color, 3, placed[i].ground);
    }
    for (const SharedTriangle& triangle : triangles) {
        GrassGround laid = {};
        laid.id = triangle.id;
        bool whole = true;
        for (int k = 0; k < 3; k++) {
            const SharedCorner& corner = triangle.corners[k];
            if (corner.point >= points.size()) {
                return false;
            }
            whole = whole && there[corner.point];
            laid.corners[k] = placed[corner.point];
            std::copy_n(corner.tint, 3, laid.corners[k].tint);
            laid.corners[k].height = corner.height;
            laid.corners[k].where = corner.where;
        }
        if (whole) {
            ground.push_back(laid);
        }
    }
    return true;
}

bool ReadGround(GrassReader& in, size_t most, std::vector<GrassGround>& ground) {
    const uint32_t triangles = in.Read<uint32_t>();
    return in.Ok() && triangles <= most && in.Append(ground, triangles);
}

bool ReadPlant(GrassField& field, GrassReader& in, uint32_t version, const GameFiles& files) {
    GrassPlant plant = {};
    const float sway = std::clamp(in.Read<float>(), 0.0f, 1.0f);
    plant.rootBlend = std::clamp(in.Read<float>(), 0.0f, 1.0f);
    float numbers[4] = {};
    in.Copy(numbers, 4);
    if (!Usable(numbers, 4)) {
        return false;
    }
    plant.density = std::clamp(numbers[0], 0.0f, kMostDensity);
    plant.smallest = std::clamp(numbers[1], 0.0f, 100.0f);
    plant.largest = std::clamp(numbers[2], plant.smallest, 100.0f);
    plant.variation = std::clamp(numbers[3], 0.0f, 1.0f);
    plant.heightVariation = 0.15f;
    if (version >= 6) {
        in.Copy(&plant.heightVariation, 1);
        if (!Usable(&plant.heightVariation, 1)) {
            return false;
        }
        plant.heightVariation = std::clamp(plant.heightVariation, 0.0f, 1.0f);
    }
    plant.seed = in.Read<uint32_t>();
    if (!ReadPicture(field, in, plant.shape.picture) ||
        !ReadShape(field, in, sway, plant.shape, plant.top, plant.reach)) {
        return false;
    }
    plant.further = 1.0f;
    float top = plant.top; // of the taller one
    const uint32_t other = version >= 7 ? in.Read<uint32_t>() : 0; // 1: with its own picture (or none), 2: the same
    if (other != 0) {
        in.Copy(&plant.farFrom, 1);
        plant.farDensity = 1.0f;
        if (version >= 8) {
            in.Copy(&plant.farDensity, 1);
            if (!Usable(&plant.farDensity, 1)) {
                return false;
            }
            plant.farDensity = std::clamp(plant.farDensity, 0.0f, 1.0f);
        }
        plant.farShape.picture = plant.shape.picture;
        float farTop, farReach;
        if (!Usable(&plant.farFrom, 1) || (other == 1 && !ReadPicture(field, in, plant.farShape.picture)) ||
            !ReadShape(field, in, sway, plant.farShape, farTop, farReach)) {
            return false;
        }
        plant.farFrom = std::max(plant.farFrom, 1.0f);
        plant.further = kFurther;
        plant.reach = std::max(plant.reach, farReach);
        top = std::max(top, farTop);
    }
    LookFromAfar(field, plant);
    const size_t most = kMostTriangles - field.ground.size();
    std::vector<GrassGround> ground;
    if (!(version >= kSharedVersion ? ReadSharedGround(in, files, most, ground) : ReadGround(in, most, ground))) {
        return false;
    }
    std::map<std::pair<int, int>, std::vector<const GrassGround*>> places;
    for (const GrassGround& triangle : ground) {
        float middle[2] = {};
        for (const GrassGroundCorner& corner : triangle.corners) {
            if (!Usable(corner.pos, 3)) {
                return false;
            }
            middle[0] += corner.pos[0] / 3.0f;
            middle[1] += corner.pos[2] / 3.0f;
        }
        places[{ (int)std::floor(middle[0] / kCellSize), (int)std::floor(middle[1] / kCellSize) }].push_back(&triangle);
    }
    for (const auto& [place, triangles] : places) {
        GrassCell cell = {};
        cell.plant = (uint32_t)field.plants.size();
        cell.first = (uint32_t)field.ground.size();
        cell.count = (uint32_t)triangles.size();
        std::fill_n(cell.low, 3, 1e9f);
        std::fill_n(cell.high, 3, -1e9f);
        for (const GrassGround* triangle : triangles) {
            for (const GrassGroundCorner& corner : triangle->corners) {
                for (int a = 0; a < 3; a++) {
                    cell.low[a] = std::min(cell.low[a], corner.pos[a]);
                    cell.high[a] = std::max(cell.high[a], corner.pos[a]);
                }
            }
            field.ground.push_back(*triangle);
        }
        for (int a = 0; a < 3; a++) {
            cell.low[a] -= plant.reach * plant.largest;
            cell.high[a] += a == 1 ? top * plant.largest : plant.reach * plant.largest;
        }
        field.cells.push_back(std::move(cell));
    }
    field.plants.push_back(plant);
    return in.Ok();
}

bool ReadField(GrassField& field, GrassReader& in, const GrassGameVertices& gameVertices) {
    if (in.Read<uint32_t>() != 0x53415247) { // "GRAS"
        return false;
    }
    const uint32_t version = in.Read<uint32_t>();
    if (version < 5 || version > kSharedVersion) {
        return false;
    }
    const uint32_t plants = in.Read<uint32_t>();
    GameFiles files;
    if (version >= kSharedVersion && !ReadGameFiles(in, gameVertices, files)) {
        return false;
    }
    for (uint32_t i = 0; i < plants; i++) {
        if (!ReadPlant(field, in, version, files)) {
            return false;
        }
    }
    return in.Ok();
}

void Empty(GrassField& field) {
    field.vertices = {};
    field.corners = {};
    field.pictures = {};
    field.plants = {};
    field.ground = {};
    field.cells = {};
    field.reach = 1.0f;
    field.swapReach = 1.0f;
    field.fullUpTo = kFullAtMost;
    field.walker = {};
    field.generation++;
}

// The same random numbers as core/grass.py.
uint32_t Mix(uint32_t value) {
    value ^= value >> 16;
    value *= 0x7FEB352Du;
    value ^= value >> 15;
    value *= 0x846CA68Bu;
    return value ^ (value >> 16);
}

double Chance(uint32_t plant, uint32_t which) {
    return Mix(plant + (which + 1) * 0x9E3779B9u) / 4294967296.0;
}

uint8_t Byte(double value) {
    return (uint8_t)std::clamp(std::lround(value), 0l, 255l);
}

void Forget(GrassCell& cell) {
    cell.stamp = 0;
    cell.copies = {};
}

} // namespace

GrassField& GetGrassField() {
    static GrassField sField;
    return sField;
}

void ClearGrass(GrassField& field) {
    if (!field.cells.empty()) {
        Empty(field);
    }
}

bool LoadGrass(GrassField& field, const std::vector<uint8_t>& data, const GrassGameVertices& gameVertices) {
    Empty(field);
    GrassReader in(data);
    if (!ReadField(field, in, gameVertices)) {
        Empty(field);
        return false;
    }
    return true;
}

void GrowGrass(GrassField& field, GrassCell& cell) {
    const GrassPlant& plant = field.plants[cell.plant];
    cell.copies.clear();
    for (uint32_t n = cell.first; n < cell.first + cell.count; n++) {
        const GrassGround& ground = field.ground[n];
        const GrassGroundCorner* c = ground.corners;
        double u[3], v[3];
        for (int a = 0; a < 3; a++) {
            u[a] = (double)c[1].pos[a] - c[0].pos[a];
            v[a] = (double)c[2].pos[a] - c[0].pos[a];
        }
        const double across[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
        const double area = std::sqrt(across[0] * across[0] + across[1] * across[1] + across[2] * across[2]) * 0.5;
        const double expected = std::min(area / 10000.0 * plant.density, 100000.0);
        const uint32_t own = Mix(plant.seed * 0x9E3779B1u + ground.id + 1);
        const uint32_t count = (uint32_t)expected + (Chance(Mix(own), 0) < expected - std::floor(expected) ? 1 : 0);
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t one = Mix(own + (i + 1) * 0x9E3779B9u);
            double s = Chance(one, 0), t = Chance(one, 1);
            if (s + t > 1.0) {
                s = 1.0 - s;
                t = 1.0 - t;
            }
            const double parts[3] = { 1.0 - s - t, s, t };
            const auto here = [&](auto get) { return parts[0] * get(c[0]) + parts[1] * get(c[1]) + parts[2] * get(c[2]); };
            const double weight = here([](const GrassGroundCorner& k) { return k.where / 255.0; });
            if (Chance(one, 2) >= weight) {
                continue;
            }
            GrassCopy copy = {};
            copy.turn = (float)(Chance(one, 3) * 6.283185307179586);
            // From the smallest where the height is painted 0 to the largest at 1, and never outside them.
            const double tall = here([](const GrassGroundCorner& k) { return k.height / 255.0; });
            const double grown = (tall + (Chance(one, 4) - tall) * plant.heightVariation) * (0.6 + 0.4 * weight);
            copy.size = (float)(plant.smallest + (plant.largest - plant.smallest) * grown);
            const double level = 1.0 + (Chance(one, 5) * 2.0 - 1.0) * plant.variation;
            const double shift = (Chance(one, 6) * 2.0 - 1.0) * plant.variation * 0.5;
            const double warm[3] = { level * (1.0 + shift), level, level * (1.0 - shift) };
            copy.rank = (float)Chance(one, 7);
            for (int a = 0; a < 3; a++) {
                copy.root[a] = (float)(c[0].pos[a] + u[a] * s + v[a] * t);
                copy.tint[a] = Byte(here([a](const GrassGroundCorner& k) { return (double)k.tint[a]; }) * warm[a]);
                copy.ground[a] = Byte(here([a](const GrassGroundCorner& k) { return (double)k.ground[a]; }));
                copy.normal[a] = (int8_t)here([a](const GrassGroundCorner& k) { return (double)k.normal[a]; });
            }
            copy.tint[3] = 64; // as tall as modelled, for its size
            copy.normal[3] = (int8_t)std::clamp(std::lround((level - 1.0) * 127.0), -127l, 127l);
            copy.ground[3] = c[0].light;
            cell.copies.push_back(copy);
        }
    }
    std::sort(cell.copies.begin(), cell.copies.end(),
              [](const GrassCopy& a, const GrassCopy& b) { return a.rank < b.rank; });
    cell.copies.shrink_to_fit();
    cell.stamp = ++field.stamps;
}

float FarShapeFrom(const GrassPlant& plant, const GrassFrame& frame) {
    if (plant.farShape.count == 0) {
        return 0.0f;
    }
    return std::max(plant.farFrom * frame.farScale, std::min(plant.farFrom, kFarAtLeast));
}

void SelectGrass(GrassField& field, const float m[4][4], GrassFrame& frame) {
    frame.ranges.clear();
    frame.nearEnd = field.nearEnd * field.reach * field.lensReach;
    frame.farEnd = field.farEnd * field.reach * field.lensReach;
    // With too much in view, the simpler shapes also start closer by, but not right in front of the camera.
    frame.farScale = field.swapReach * field.lensReach;
    frame.fullUpTo = field.fullUpTo * field.lensReach;
    bool bare = true; // nothing grown yet: fill the whole view at once
    static std::vector<std::pair<float, uint32_t>> sSeen;
    sSeen.clear();
    for (uint32_t index = 0; index < field.cells.size(); index++) {
        GrassCell& cell = field.cells[index];
        const GrassPlant& plant = field.plants[cell.plant];
        float square = 0.0f;
        for (int a = 0; a < 3; a++) {
            const float away = std::max({ cell.low[a] - frame.eye[a], frame.eye[a] - cell.high[a], 0.0f });
            square += away * away;
        }
        const float distance = std::sqrt(square);
        if (cell.stamp != 0) {
            bare = false;
            if (distance > field.farEnd * plant.further * field.lensReach + kForget) {
                Forget(cell);
            }
        }
        if (distance >= frame.farEnd * plant.further) {
            continue;
        }
        // Outside when all eight corners are past the same side of the view.
        unsigned outside = 0x1F;
        const float swing = 30.0f; // how far the wind can move a plant
        for (int i = 0; i < 8 && outside != 0; i++) {
            const float p[4] = { (i & 1) ? cell.high[0] + swing : cell.low[0] - swing, (i & 2) ? cell.high[1] : cell.low[1] - swing,
                                 (i & 4) ? cell.high[2] + swing : cell.low[2] - swing, 1.0f };
            float clip[4] = {};
            for (int r = 0; r < 4; r++) {
                for (int c = 0; c < 4; c++) {
                    clip[c] += p[r] * m[r][c];
                }
            }
            outside &= (clip[0] < -clip[3] ? 1u : 0u) | (clip[0] > clip[3] ? 2u : 0u) | (clip[1] < -clip[3] ? 4u : 0u) |
                       (clip[1] > clip[3] ? 8u : 0u) | (clip[3] <= 0.0f ? 16u : 0u);
        }
        if (outside == 0) {
            sSeen.push_back({ distance, index });
        }
    }
    // Nearest first: they are grown first, and hide what's behind them.
    std::sort(sSeen.begin(), sSeen.end());
    size_t grown = 0, drawn = 0;
    bool swapsCloser = false; // a far shape could still take over closer by
    for (const auto& [distance, index] : sSeen) {
        GrassCell& cell = field.cells[index];
        if (cell.stamp == 0) {
            if (!bare && grown >= kMostGrown) {
                continue; // next frame
            }
            GrowGrass(field, cell);
            grown += cell.copies.size();
        }
        // The shader makes plants smaller by the same measure, so none disappear at once.
        const GrassPlant& plant = field.plants[cell.plant];
        const float keep = (frame.farEnd - distance / plant.further) / (frame.farEnd - frame.nearEnd);
        // They are sorted by rank.
        const auto upTo = [&cell](float rank) {
            return std::partition_point(cell.copies.begin(), cell.copies.end(),
                                        [rank](const GrassCopy& copy) { return copy.rank < rank; });
        };
        const auto end = upTo(keep);
        const uint32_t copies = (uint32_t)(upTo(keep * GrassShare(distance, frame.fullUpTo)) - cell.copies.begin());
        if (copies > 0) {
            GrassRange range = { index, copies, 0, true, false };
            if (plant.farShape.count > 0) {
                range.farCopies = (uint32_t)(std::min(end, upTo(plant.farDensity)) - cell.copies.begin());
                float square = 0.0f; // to its furthest corner
                for (int a = 0; a < 3; a++) {
                    const float away = std::max(frame.eye[a] - cell.low[a], cell.high[a] - frame.eye[a]);
                    square += away * away;
                }
                const float swap = FarShapeFrom(plant, frame);
                range.close = distance < swap * (GrassSwap::kNearGone + GrassSwap::kSpread);
                range.away = std::sqrt(square) > swap * GrassSwap::kFarStarts;
                swapsCloser |= swap > kFarAtLeast;
            }
            frame.ranges.push_back(range);
            drawn += (size_t)copies * (range.close ? plant.shape.count : 0) +
                     (size_t)range.farCopies * (range.away ? plant.farShape.count : 0);
        }
    }
    // Little by little, so the edge of the grass never jumps.
    if (drawn > kMostDrawn) {
        // Faster the further over it is: a thick field would be slow for seconds.
        const float less = std::clamp(std::sqrt((float)kMostDrawn / drawn), 0.85f, 0.99f);
        if (swapsCloser) {
            field.swapReach *= less;
        } else if (field.fullUpTo > kFullAtLeast) {
            field.fullUpTo = std::max(field.fullUpTo * less, kFullAtLeast);
        } else {
            field.reach = std::max(field.reach * 0.98f, 0.15f);
        }
    } else if (drawn < kMostDrawn * 3 / 4) {
        if (field.reach < 1.0f) {
            field.reach = std::min(field.reach * 1.01f, 1.0f);
        } else if (field.fullUpTo < kFullAtMost) {
            field.fullUpTo = std::min(field.fullUpTo * 1.01f, kFullAtMost);
        } else {
            field.swapReach = std::min(field.swapReach * 1.01f, 1.0f);
        }
    }
}

void StepWalker(GrassWalker& walker, float seconds) {
    constexpr int N = GrassWalker::kCells;
    constexpr float kCell = GrassWalker::kCell, kRun = 100.0f; // units a second
    if (seconds <= 0.0f || (!walker.here && walker.spots.empty())) {
        return;
    }
    float reach = 0.0f;
    for (int c = 0; c < 3; c++) {
        reach = std::max(reach, fabsf(walker.feet[c] - walker.at[c]));
    }
    if (walker.spots.empty() || (walker.here && reach > 200.0f)) { // just arrived, or put somewhere else
        walker.spots.assign(N * N, { { 0.0f, 0.0f }, 0.0f, walker.feet[1] });
        walker.speeds.assign(N * N * 2, 0.0f);
        walker.places.assign(N * N * 2, INT32_MIN);
        std::copy_n(walker.feet, 3, walker.at);
        walker.run = 0.0f;
    }
    walker.clock = fmodf(walker.clock + seconds, 1000.0f);

    // Small steps in time, or the stiffest blades would fly off.
    const int parts = (int)ceilf(seconds * 120.0f);
    const float dt = seconds / parts;
    for (int part = 0; part < parts; part++) {
        float way[2] = {};
        if (walker.here) {
            const float glide = 1.0f - expf(-25.0f * dt);
            const float moved[2] = { (walker.feet[0] - walker.at[0]) * glide, (walker.feet[2] - walker.at[2]) * glide };
            walker.at[0] += moved[0];
            walker.at[1] += (walker.feet[1] - walker.at[1]) * glide;
            walker.at[2] += moved[1];
            const float step = hypotf(moved[0], moved[1]);
            walker.walked = fmodf(walker.walked + step, 5400.0f);
            const float run = std::min(step / dt / kRun, 1.0f);
            walker.run += (run - walker.run) * (1.0f - expf(-10.0f * dt));
            if (step > 1e-4f) {
                way[0] = moved[0] / step * walker.run;
                way[1] = moved[1] / step * walker.run;
            }
        }
        // One leg after the other, a step every 27 units: the push comes in strokes, left and right.
        const float stride = walker.walked * 3.14159265f / 27.0f;
        const float stroke = 1.0f - walker.run * 0.35f * (0.5f + 0.5f * cosf(stride * 2.0f));
        const float leg = sinf(stride) * 5.0f;
        const float middle[2] = { walker.at[0] - way[1] * leg, walker.at[2] + way[0] * leg };
        const float reach = walker.width + 13.0f;
        const float touch = walker.here ? std::clamp(1.0f - (walker.above - 10.0f) / 20.0f, 0.0f, 1.0f) : 0.0f;
        const float hard = (0.3f + 0.75f * walker.run) * stroke;
        const int firstX = (int)floorf(walker.at[0] / kCell) - N / 2, firstZ = (int)floorf(walker.at[2] / kCell) - N / 2;
        for (int z = firstZ; z < firstZ + N; z++) {
            for (int x = firstX; x < firstX + N; x++) {
                const size_t i = (size_t)(((z % N) + N) % N) * N + ((x % N) + N) % N;
                GrassWalker::Spot& spot = walker.spots[i];
                float* speed = &walker.speeds[i * 2];
                if (walker.places[i * 2] != x || walker.places[i * 2 + 1] != z) {
                    walker.places[i * 2] = x;
                    walker.places[i * 2 + 1] = z;
                    spot = { { 0.0f, 0.0f }, 0.0f, walker.at[1] };
                    speed[0] = speed[1] = 0.0f;
                }
                const float dx = (x + 0.5f) * kCell - middle[0], dz = (z + 0.5f) * kCell - middle[1];
                const float away = sqrtf(dx * dx + dz * dz);
                float held = 0.0f;
                if (away < reach && touch > 0.0f) {
                    const float t = std::clamp((reach - away) / (reach * 0.75f), 0.0f, 1.0f);
                    held = t * t * (3.0f - 2.0f * t) * touch;
                    spot.ground = walker.at[1];
                } else if (spot.shake < 1e-3f && fabsf(spot.lean[0]) + fabsf(spot.lean[1]) < 1e-3f) {
                    spot = { { 0.0f, 0.0f }, 0.0f, spot.ground };
                    speed[0] = speed[1] = 0.0f;
                    continue;
                }
                // Every spot has its own stiffness, so neighbours drift apart while they swing back.
                const float own = (float)(Mix((uint32_t)x * 73856093u ^ (uint32_t)z * 19349663u) & 0xFFFF) / 65535.0f;
                const float stiff = 4.2f + 2.6f * own;
                const float damp = 2.0f * 0.3f * stiff + 12.0f * held;
                float side[2] = { dx / (away + 4.0f), dz / (away + 4.0f) };
                // What he has passed isn't shoved backwards.
                const float behind = std::min(side[0] * way[0] + side[1] * way[1], 0.0f);
                side[0] -= behind * way[0];
                side[1] -= behind * way[1];
                for (int c = 0; c < 2; c++) {
                    const float wanted = (side[c] * 1.05f + way[c] * 0.6f) * hard;
                    speed[c] += (150.0f * held * (wanted - spot.lean[c]) - stiff * stiff * spot.lean[c] - damp * speed[c]) * dt;
                    spot.lean[c] += speed[c] * dt;
                }
                const float fast = std::min(hypotf(speed[0], speed[1]) * 0.22f, 1.0f);
                spot.shake = std::max(spot.shake * expf(-1.7f * dt), fast);
            }
        }
    }
}

} // namespace Fast
