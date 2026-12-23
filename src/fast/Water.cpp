#include "fast/Water.h"

#include <chrono>
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>
#include <utility>

namespace Fast {

WaterField& GetWaterField() {
    static WaterField field;
    return field;
}

std::vector<MistBank>& GetMist() {
    static std::vector<MistBank> mist;
    return mist;
}

bool WaterBelow(const std::array<float, 3>* places, size_t count, float top, float* surface) {
    bool found = false;
    for (const WaterArea& area : GetWaterField().areas) {
        if (area.surface > top - 10.0f || (found && area.surface <= *surface)) {
            continue;
        }
        for (size_t i = 0; i < count; i++) {
            if (places[i][0] > area.left - 100.0f && places[i][0] < area.right + 100.0f &&
                places[i][2] > area.back - 100.0f && places[i][2] < area.front + 100.0f) {
                *surface = area.surface;
                found = true;
                break;
            }
        }
    }
    return found;
}

bool GoesOnBelowWater(const std::array<float, 3>* places, size_t count, float top) {
    for (const WaterArea& area : GetWaterField().areas) {
        if (area.surface < top - 10.0f || area.surface > top + 3.0f) {
            continue;
        }
        for (size_t i = 0; i < count; i++) {
            if (places[i][0] > area.left - 100.0f && places[i][0] < area.right + 100.0f &&
                places[i][2] > area.back - 100.0f && places[i][2] < area.front + 100.0f) {
                return true;
            }
        }
    }
    return false;
}

namespace {

// Whether there's a water surface at about that height there.
bool SurfaceAt(const std::vector<std::array<float, 3>>& surfaces, float x, float y, float z) {
    for (size_t i = 0; i + 2 < surfaces.size(); i += 3) {
        const auto &a = surfaces[i], &b = surfaces[i + 1], &c = surfaces[i + 2];
        if (fabsf(a[1] - y) > 15.0f) {
            continue;
        }
        const float d = (b[0] - x) * (a[2] - z) - (a[0] - x) * (b[2] - z);
        const float e = (c[0] - x) * (b[2] - z) - (b[0] - x) * (c[2] - z);
        const float f = (a[0] - x) * (c[2] - z) - (c[0] - x) * (a[2] - z);
        if ((d >= 0.0f && e >= 0.0f && f >= 0.0f) || (d <= 0.0f && e <= 0.0f && f <= 0.0f)) {
            return true;
        }
    }
    return false;
}

// Uneven, 0..1, and always the same at the same place.
float Uneven(float at, int own) {
    const auto chance = [own](int n) {
        uint32_t h = (uint32_t)(n * 73 + own * 1013) * 2654435761u;
        h = (h ^ (h >> 15)) * 2246822519u;
        return (float)((h ^ (h >> 13)) & 0xFFFF) / 65535.0f;
    };
    const float cell = floorf(at), f = at - cell;
    return chance((int)cell) + (chance((int)cell + 1) - chance((int)cell)) * f * f * (3.0f - 2.0f * f);
}

float Smooth(float from, float to, float x) {
    const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// How long falling water takes for a way; kFallFs moves it by the same.
float Since(float fallen) {
    return fallen >= 0.0f ? sqrtf(fallen + 12.0f) : 3.4641f + fallen * 0.14434f;
}

// Lays a fine, rounded sheet over the game's flat one. places: its corners as across, height, forward.
// False if it isn't a simple sheet.
bool RoundWaterfall(Waterfall& fall, const std::vector<std::array<float, 3>>& places, const float (&axis)[2],
                    const std::vector<std::array<float, 3>>& surfaces) {
    struct Level {
        float y, forward, least, most;
        int count;
    };
    std::vector<std::array<float, 3>> sorted = places;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a[1] > b[1]; });
    std::vector<Level> levels;
    for (const auto& p : sorted) {
        if (levels.empty() || levels.back().y - p[1] > 2.0f) {
            levels.push_back({ p[1], 0.0f, 1e9f, -1e9f, 0 });
        }
        Level& level = levels.back();
        level.forward += p[2];
        level.count++;
        level.least = std::min(level.least, p[0]);
        level.most = std::max(level.most, p[0]);
    }
    std::vector<Level> full;
    for (Level& level : levels) {
        level.forward /= level.count;
        if (level.most - level.least > fall.wide * 0.6f) {
            full.push_back(level);
        }
    }
    if (full.size() < 2) {
        return false;
    }
    const auto at = [&](float y) {
        size_t i = 1;
        while (i + 1 < full.size() && full[i].y > y) {
            i++;
        }
        const Level &a = full[i - 1], &b = full[i];
        const float t = std::clamp((a.y - y) / std::max(a.y - b.y, 0.01f), 0.0f, 1.0f);
        return Level{ y, a.forward + (b.forward - a.forward) * t, a.least + (b.least - a.least) * t,
                      a.most + (b.most - a.most) * t, 1 };
    };
    for (const auto& p : places) {
        if (fabsf(at(p[1]).forward - p[2]) > 25.0f) {
            return false;
        }
    }
    const float top = full.front().y, high = top - fall.foot;
    const auto point = [&](float u, float forward, float* x, float* z) {
        *x = u * axis[0] + forward * axis[1];
        *z = u * axis[1] - forward * axis[0];
    };
    // Which way is out: where the water below is, and the water above isn't.
    float votes = 0.0f, above = 0.0f;
    const Level rim = at(top), low = at(fall.foot);
    for (const float t : { 0.2f, 0.4f, 0.6f, 0.8f }) {
        for (const float side : { -1.0f, 1.0f }) {
            for (const float beyond : { 25.0f, 60.0f }) {
                float x, z;
                point(rim.least + (rim.most - rim.least) * t, rim.forward + side * beyond, &x, &z);
                const float there = SurfaceAt(surfaces, x, top, z) ? 1.0f : 0.0f;
                above += side * there;
                point(low.least + (low.most - low.least) * t, low.forward + side * beyond, &x, &z);
                votes += side * ((SurfaceAt(surfaces, x, fall.foot, z) ? 1.0f : 0.0f) - 2.0f * there);
            }
        }
    }
    votes += (low.forward - rim.forward) * 0.2f;
    if (fabsf(votes) < 0.5f) {
        return false;
    }
    const float out = votes > 0.0f ? 1.0f : -1.0f;
    // Water at the top right behind it: it comes over a brink, thrown forward by its own speed.
    const bool brink = -above * out >= 3.0f && fabsf(low.forward - rim.forward) < high * 0.3f;

    struct Row {
        float y, forward, least, most, fallen;
    };
    std::vector<Row> rows;
    if (brink) {
        const float back = 135.0f, reach = std::clamp(4.2f * sqrtf(high), 14.0f, 110.0f);
        for (int i = 0; i <= 14; i++) {
            const float t = i / 14.0f;
            rows.push_back({ top + 1.2f, rim.forward - out * back * (1.0f - t), rim.least, rim.most, 0.0f });
        }
        const int steps = high < 200.0f ? 22 : 48;
        for (int i = 1; i <= steps; i++) {
            const float t = i / (float)steps, y = top + 1.2f - (high + 10.0f) * t * t;
            const Level wall = at(y);
            // Never behind the wall it comes down along.
            const float forward = std::max(reach * t + rim.forward * out, wall.forward * out + reach * t);
            rows.push_back({ y, forward * out, wall.least, wall.most, 0.0f });
        }
    } else {
        const int steps = 56;
        for (int i = 0; i <= steps; i++) {
            const float y = top - (high + 10.0f) * i / steps;
            const Level level = at(y);
            rows.push_back({ y, level.forward, level.least, level.most, 0.0f });
        }
        // Round its bends.
        for (int pass = 0; pass < 6; pass++) {
            for (size_t i = 1; i + 1 < rows.size(); i++) {
                const float middle = (rows[i - 1].forward + rows[i + 1].forward) * 0.5f;
                rows[i].forward = (rows[i].forward + middle) * 0.5f;
            }
        }
    }
    const size_t edge = brink ? 14 : 0;
    for (size_t i = edge + 1; i < rows.size(); i++) {
        rows[i].fallen = rows[i - 1].fallen + hypotf(rows[i].y - rows[i - 1].y, rows[i].forward - rows[i - 1].forward);
    }
    for (size_t i = edge; i-- > 0;) {
        rows[i].fallen = rows[i + 1].fallen - fabsf(rows[i + 1].forward - rows[i].forward);
    }
    const int columns = (int)std::clamp(fall.wide / (high < 200.0f ? 4.0f : 8.0f), 8.0f, 128.0f);
    const auto corner = [&](const Row& row, int column) {
        const float t = column / (float)columns;
        float u = row.least + (row.most - row.least) * t, forward = row.forward, y = row.y;
        // At the very ends it keeps to the edge it comes over: past a corner of the rock it would stick out.
        const float inside = high < 200.0f ? Smooth(0.0f, 24.0f, std::min(u - row.least, row.most - u)) : 1.0f;
        // The rock it comes over isn't even, so no two places of it are alike.
        const float down = std::clamp(row.fallen / std::max(high, 1.0f), 0.0f, 1.0f);
        const float broad = Uneven(u / 74.0f, 1), middle = Uneven(u / 27.0f, 2), fine = Uneven(u / 10.0f, 3);
        const float size = high < 200.0f ? 1.0f : 2.2f;
        if (brink && row.fallen > 0.0f) {
            // Some of it shoots out, some runs down close to the rock.
            const float thrown = (row.forward - rim.forward) * out;
            float way = thrown * (0.25f + (1.0f * broad + 0.55f * (middle - 0.5f)) * (0.35f + 0.65f * inside));
            // Ledges that throw it out again, each at its own height.
            const float ledge = 0.25f + 0.5f * Uneven(u / 41.0f, 4), juts = Smooth(0.5f, 0.8f, Uneven(u / 33.0f, 5));
            way += juts * 11.0f * size * Smooth(ledge - 0.06f, ledge + 0.10f, down);
            way += (fine - 0.5f) * 5.0f * size * Smooth(0.0f, 0.3f, down);
            if (high < 200.0f) {
                // Rounds off to the rock at both ends, or its side would stick out past the rock's corner.
                const float end = 1.0f - std::clamp(std::min(u - row.least, row.most - u) / 26.0f, 0.0f, 1.0f);
                way *= sqrtf(std::max(1.0f - end * end, 0.0f));
            }
            forward = rim.forward + out * std::max(way, 1.0f);
        }
        if (brink) {
            // The edge juts out here and there, and past it the water sinks at once or holds on a little. Never into
            // the rock: that would show through as a dark slit.
            const float juts = (middle * 0.6f + broad * 0.4f) * 9.0f * size * inside;
            forward += out * juts * Smooth(-20.0f, 0.0f, row.fallen) * (1.0f - 0.5f * down);
            const float past = (forward - rim.forward) * out;
            y -= 6.0f * Uneven(u / 19.0f, 6) * size * Smooth(4.0f, 16.0f, past) * (1.0f - down);
            y += 1.5f * fine * (1.0f - Smooth(0.0f, 0.3f, down)) * Smooth(-30.0f, -10.0f, row.fallen);
        } else {
            const float over = Smooth(0.0f, 0.15f, down);
            forward += out * over * ((broad - 0.35f) * 34.0f + (middle - 0.5f) * 18.0f);
            // The sides wander in and out.
            const float from = t < 0.5f ? 1.0f - t * 2.0f : t * 2.0f - 1.0f;
            const float in = Uneven(row.y / 520.0f, t < 0.5f ? 7 : 8) * 0.75f + Uneven(row.y / 210.0f, t < 0.5f ? 9 : 10) * 0.25f;
            u += (t < 0.5f ? 1.0f : -1.0f) * from * from * over * (in - 0.25f) * fall.wide * 0.11f;
        }
        float x, z;
        point(u, forward, &x, &z);
        return WaterFrame::Corner{ { x, y, z }, { t * fall.wide, row.fallen, Since(row.fallen) } };
    };
    fall.corners.clear();
    for (size_t i = 0; i + 1 < rows.size(); i++) {
        for (int c = 0; c < columns; c++) {
            const WaterFrame::Corner q[4] = { corner(rows[i], c), corner(rows[i], c + 1), corner(rows[i + 1], c + 1),
                                              corner(rows[i + 1], c) };
            for (const int k : { 0, 1, 2, 0, 2, 3 }) {
                fall.corners.push_back(q[k]);
            }
        }
    }
    float x, z;
    fall.body.clear();
    if (brink && high < 200.0f) {
        float across[2], forth[2];
        point(1.0f, 0.0f, &across[0], &across[1]);
        point(0.0f, 1.0f, &forth[0], &forth[1]);
        // The same shape, nearer to the rock. in: 1 is right at it.
        const auto within = [&](const Row& row, int column, float in) {
            WaterFrame::Corner c = corner(row, column);
            const float from = (c.pos[0] * forth[0] + c.pos[2] * forth[1] - rim.forward) * out;
            const float less = in >= 1.0f ? from + 3.0f : std::max(from, 0.0f) * in;
            c.pos[0] -= forth[0] * out * less;
            c.pos[2] -= forth[1] * out * less;
            c.pos[1] -= 1.0f;
            return c;
        };
        const auto add = [&](const WaterFrame::Corner& a, const WaterFrame::Corner& b, const WaterFrame::Corner& c,
                             const WaterFrame::Corner& d) { fall.body.insert(fall.body.end(), { a, b, c, a, c, d }); };
        for (size_t i = edge - 2; i + 1 < rows.size(); i++) { // from just behind the edge, so the rock can't show there
            for (int c = 0; c < columns; c++) {
                add(within(rows[i], c, 0.22f), within(rows[i], c + 1, 0.22f), within(rows[i + 1], c + 1, 0.22f),
                    within(rows[i + 1], c, 0.22f));
            }
            for (const int end : { 0, columns }) {
                add(within(rows[i], end, 0.0f), within(rows[i], end, 1.0f), within(rows[i + 1], end, 1.0f),
                    within(rows[i + 1], end, 0.0f));
            }
        }
    }
    point(0.0f, out, &x, &z);
    fall.out[0] = x;
    fall.out[1] = z;
    point(rows.back().least, rows.back().forward, &fall.landing[0][0], &fall.landing[0][1]);
    point(rows.back().most, rows.back().forward, &fall.landing[1][0], &fall.landing[1][1]);
    return true;
}

} // namespace

std::vector<Waterfall> FindWaterfalls(const std::vector<std::array<float, 3>>& corners,
                                      const std::vector<std::array<float, 3>>& surfaces) {
    // The game can draw the same sheet twice; triangles belong together where they share a corner.
    using Point = std::array<int, 3>;
    const size_t triangles = corners.size() / 3;
    std::vector<size_t> group(triangles);
    std::iota(group.begin(), group.end(), (size_t)0);
    const auto root = [&](size_t i) {
        while (group[i] != i) {
            i = group[i] = group[group[i]];
        }
        return i;
    };
    std::set<std::array<Point, 3>> seen;
    std::map<Point, size_t> at;
    std::vector<bool> twice(triangles, false);
    for (size_t t = 0; t < triangles; t++) {
        std::array<Point, 3> points;
        for (int k = 0; k < 3; k++) {
            const auto& c = corners[t * 3 + k];
            points[k] = { (int)lroundf(c[0]), (int)lroundf(c[1]), (int)lroundf(c[2]) };
        }
        std::array<Point, 3> key = points;
        std::sort(key.begin(), key.end());
        if (!seen.insert(key).second) {
            twice[t] = true;
            continue;
        }
        for (const Point& point : points) {
            const auto [other, added] = at.insert({ point, t });
            if (!added) {
                group[root(t)] = root(other->second);
            }
        }
    }
    std::map<size_t, std::vector<size_t>> groups;
    for (size_t t = 0; t < triangles; t++) {
        if (!twice[t]) {
            groups[root(t)].push_back(t);
        }
    }
    std::vector<Waterfall> falls;
    for (const auto& [first, members] : groups) {
        // Across: level, along the sheet; the larger triangles say most.
        float across[2] = {};
        Waterfall fall;
        std::fill(fall.least, fall.least + 3, 1e9f);
        std::fill(fall.most, fall.most + 3, -1e9f);
        std::vector<std::array<float, 3>> places;
        const float* highest = nullptr;
        for (const size_t t : members) {
            const auto *a = &corners[t * 3], *b = a + 1, *c = a + 2;
            float u[3], v[3];
            for (int k = 0; k < 3; k++) {
                u[k] = (*b)[k] - (*a)[k];
                v[k] = (*c)[k] - (*a)[k];
            }
            float x = -(u[0] * v[1] - u[1] * v[0]), z = u[1] * v[2] - u[2] * v[1]; // up x normal: level
            if (x * across[0] + z * across[1] < 0.0f) {
                x = -x;
                z = -z;
            }
            across[0] += x;
            across[1] += z;
            for (int k = 0; k < 3; k++) {
                const auto& p = corners[t * 3 + k];
                for (int i = 0; i < 3; i++) {
                    fall.least[i] = std::min(fall.least[i], p[i]);
                    fall.most[i] = std::max(fall.most[i], p[i]);
                }
                if (highest == nullptr || p[1] > highest[1]) {
                    highest = p.data();
                }
                places.push_back(p);
            }
        }
        const float length = sqrtf(across[0] * across[0] + across[1] * across[1]);
        if (length < 1.0f || !WaterBelow(places.data(), places.size(), fall.most[1], &fall.foot)) {
            continue;
        }
        // The same way round every time, or the pattern would jump.
        const float side = (across[0] + across[1] * 0.01f < 0.0f ? -1.0f : 1.0f) / length;
        const float x = across[0] * side, z = across[1] * side;
        float least = 1e9f, most = -1e9f;
        for (const auto& p : places) {
            least = std::min(least, p[0] * x + p[2] * z);
            most = std::max(most, p[0] * x + p[2] * z);
        }
        fall.wide = most - least;
        if (fall.wide < 20.0f) {
            continue;
        }
        std::vector<std::array<float, 3>> flat;
        for (const auto& p : places) {
            flat.push_back({ p[0] * x + p[2] * z, p[1], p[0] * z - p[2] * x });
            // How far it fell, counting the way forward where the sheet leans out.
            const float forward = fabsf((p[0] - highest[0]) * z - (p[2] - highest[2]) * x);
            const float fallen = highest[1] - p[1] + forward;
            fall.corners.push_back({ { p[0], p[1], p[2] }, { p[0] * x + p[2] * z - least, fallen, Since(fallen) } });
        }
        const float middle = (highest[0] * z - highest[2] * x);
        for (int end = 0; end < 2; end++) {
            const float u = end == 0 ? least : most;
            fall.landing[end][0] = u * x + middle * z;
            fall.landing[end][1] = u * z - middle * x;
        }
        RoundWaterfall(fall, flat, { x, z }, surfaces); // or it stays as the game has it
        falls.push_back(std::move(fall));
    }
    return falls;
}

void FindShore(WaterFrame& frame) {
    frame.shore.clear();
    if (frame.solid || frame.custom || !GetWaterField().waves) {
        return;
    }
    frame.shore = frame.corners;
    // An edge only one triangle has is the rim of the water.
    const float reach = 220.0f; // kWaterFs knows it too
    using Point = std::pair<int, int>;
    std::map<std::pair<Point, Point>, std::pair<int, size_t>> edges;
    const auto point = [&](size_t i) {
        return Point((int)lroundf(frame.corners[i].pos[0]), (int)lroundf(frame.corners[i].pos[2]));
    };
    for (size_t i = 0; i < frame.corners.size(); i++) {
        const size_t next = i % 3 == 2 ? i - 2 : i + 1;
        const Point a = point(i), b = point(next);
        auto& edge = edges[{ std::min(a, b), std::max(a, b) }];
        edge.first++;
        edge.second = i;
    }
    for (const auto& [ends, edge] : edges) {
        if (edge.first != 1) {
            continue;
        }
        const size_t i = edge.second;
        const float* a = frame.corners[i].pos;
        const float* b = frame.corners[i % 3 == 2 ? i - 2 : i + 1].pos;
        const float dx = b[0] - a[0], dz = b[2] - a[2], length = sqrtf(dx * dx + dz * dz);
        if (length < 0.5f) {
            continue;
        }
        // A strip to both sides of it, longer by as much at both ends.
        const float x = dx / length * reach, z = dz / length * reach, y = a[1];
        const WaterFrame::Corner q[4] = { { { a[0] - x - z, y, a[2] - z + x }, { 1.0f, -reach, length } },
                                          { { a[0] - x + z, y, a[2] - z - x }, { -1.0f, -reach, length } },
                                          { { b[0] + x + z, y, b[2] + z - x }, { -1.0f, length + reach, length } },
                                          { { b[0] + x - z, y, b[2] + z + x }, { 1.0f, length + reach, length } } };
        for (int k : { 0, 1, 2, 0, 2, 3 }) {
            frame.shore.push_back(q[k]);
        }
    }
}

void FindRocks(WaterField& field, const std::vector<std::array<float, 3>>& corners) {
    WaterField::Rocks& rocks = field.rocks;
    rocks.closeness.clear();
    rocks.width = rocks.height = 0;
    rocks.version++;
    std::fill(rocks.surfaces, rocks.surfaces + 4, -1e6f);
    int heights = 0;
    for (const WaterArea& area : field.areas) {
        if (heights < 4 && std::none_of(rocks.surfaces, rocks.surfaces + heights,
                                        [&](float surface) { return fabsf(surface - area.surface) < 2.0f; })) {
            rocks.surfaces[heights++] = area.surface;
        }
    }
    struct Line {
        float x[2], z[2];
        int height;
    };
    std::vector<Line> lines;
    float left = 1e6f, right = -1e6f, back = 1e6f, front = -1e6f;
    for (size_t i = 0; i + 2 < corners.size(); i += 3) {
        for (int h = 0; h < heights; h++) {
            Line line;
            int ends = 0;
            for (int k = 0; k < 3; k++) {
                const auto &a = corners[i + k], &b = corners[i + (k + 1) % 3];
                const float over = a[1] - rocks.surfaces[h], other = b[1] - rocks.surfaces[h];
                if ((over > 0.0f) != (other > 0.0f) && ends < 2) {
                    const float t = over / (over - other);
                    line.x[ends] = a[0] + (b[0] - a[0]) * t;
                    line.z[ends++] = a[2] + (b[2] - a[2]) * t;
                }
            }
            if (ends == 2) {
                line.height = h;
                lines.push_back(line);
                left = std::min({ left, line.x[0], line.x[1] });
                right = std::max({ right, line.x[0], line.x[1] });
                back = std::min({ back, line.z[0], line.z[1] });
                front = std::max({ front, line.z[0], line.z[1] });
            }
        }
    }
    if (lines.empty()) {
        return;
    }
    constexpr float kFar = WaterField::kRockFoam;
    left -= kFar + 10.0f;
    back -= kFar + 10.0f;
    const float wide = right + kFar + 10.0f - left, deep = front + kFar + 10.0f - back;
    const float size = std::max(std::max(wide, deep) / 1400.0f, 4.0f);
    rocks.left = left;
    rocks.back = back;
    rocks.size = size;
    rocks.width = (int)ceilf(wide / size);
    rocks.height = (int)ceilf(deep / size);
    rocks.closeness.assign((size_t)rocks.width * rocks.height * 4, 0);
    for (const Line& line : lines) {
        const float dx = line.x[1] - line.x[0], dz = line.z[1] - line.z[0], all = dx * dx + dz * dz;
        const int x0 = std::max((int)((std::min(line.x[0], line.x[1]) - kFar - left) / size), 0);
        const int x1 = std::min((int)((std::max(line.x[0], line.x[1]) + kFar - left) / size), rocks.width - 1);
        const int z0 = std::max((int)((std::min(line.z[0], line.z[1]) - kFar - back) / size), 0);
        const int z1 = std::min((int)((std::max(line.z[0], line.z[1]) + kFar - back) / size), rocks.height - 1);
        for (int z = z0; z <= z1; z++) {
            for (int x = x0; x <= x1; x++) {
                const float px = left + (x + 0.5f) * size - line.x[0], pz = back + (z + 0.5f) * size - line.z[0];
                const float t = all > 0.0f ? std::clamp((px * dx + pz * dz) / all, 0.0f, 1.0f) : 0.0f;
                const float away = hypotf(px - dx * t, pz - dz * t);
                if (away < kFar) {
                    uint8_t& closeness = rocks.closeness[((size_t)z * rocks.width + x) * 4 + line.height];
                    closeness = std::max(closeness, (uint8_t)((1.0f - away / kFar) * 255.0f));
                }
            }
        }
    }
}

float WaterTime() {
    static const auto sStart = std::chrono::steady_clock::now();
    return fmodf(std::chrono::duration<float>(std::chrono::steady_clock::now() - sStart).count(), 10000.0f);
}

// The same waves as in kWaterFs (chance, hills, reach, waves and swash there): change both together.
namespace {
float Fract(float v) {
    return v - floorf(v);
}
float Chance(float x, float y) {
    float a = Fract(x * 0.1031f), b = Fract(y * 0.1031f), c = a;
    const float more = a * (b + 33.33f) + b * (c + 33.33f) + c * (a + 33.33f);
    a += more;
    b += more;
    c += more;
    return Fract((a + b) * c);
}
float Hills(float x, float y) {
    const float i = floorf(x), j = floorf(y), f = x - i, g = y - j;
    const float u = f * f * f * (f * (f * 6.0f - 15.0f) + 10.0f), v = g * g * g * (g * (g * 6.0f - 15.0f) + 10.0f);
    const float a = Chance(i, j), b = Chance(i + 1.0f, j), c = Chance(i, j + 1.0f), d = Chance(i + 1.0f, j + 1.0f);
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}
float WaveUp(float x, float z, float time, float pace, float which) {
    const float t = time * pace + Hills(time * pace * 0.7f, which) * 0.9f +
                    Hills(x / 420.0f + which, z / 420.0f + which) * 1.6f;
    float n = floorf(t);
    const float wave = t - n, crest = 0.2f + 0.2f * Chance(n, which);
    n += which * 50.0f;
    const float ownX = Chance(n, 3.7f) * 60.0f, ownZ = Chance(n, 8.1f) * 60.0f;
    const float lumps = Hills(x / 85.0f + ownX, z / 85.0f + ownZ) * 0.6f + Hills(x / 34.0f + ownZ, z / 34.0f + ownX) * 0.4f;
    const float reach = (2.0f + 13.0f * lumps) * (0.3f + 0.7f * Chance(n, 5.3f));
    return Smooth(0.0f, crest, wave) * (1.0f - Smooth(crest, 1.0f, wave)) * reach;
}
} // namespace

bool WaveCovers(const WaterField& field, float x, float z, float under) {
    if (!field.waves || under >= 30.0f) {
        return under > 0.0f;
    }
    const float time = WaterTime();
    const float rest = 0.5f + 2.0f * Hills(x / 60.0f + time * 0.03f, z / 60.0f + time * 0.03f);
    const float up = std::max(WaveUp(x, z, time, 0.11f, 3.0f), WaveUp(x, z, time, 0.071f, 11.0f));
    float risen = std::min((rest + up) * 0.4f - 4.0f, 0.0f);
    // Water drawn in Blender says how much it moves.
    for (size_t i = 0; i + 2 < field.shape.size(); i += 3) {
        const auto &a = field.shape[i], &b = field.shape[i + 1], &c = field.shape[i + 2];
        const float all = (b[0] - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (b[2] - a[2]);
        if (fabsf(all) < 0.001f) {
            continue;
        }
        const float v = ((x - a[0]) * (c[2] - a[2]) - (c[0] - a[0]) * (z - a[2])) / all;
        const float w = ((b[0] - a[0]) * (z - a[2]) - (x - a[0]) * (b[2] - a[2])) / all;
        if (v >= 0.0f && w >= 0.0f && v + w <= 1.0f) {
            risen *= a[3] + (b[3] - a[3]) * v + (c[3] - a[3]) * w;
            break;
        }
    }
    return under + risen * (1.0f - Smooth(0.0f, 30.0f, under)) > 0.2f;
}

} // namespace Fast
