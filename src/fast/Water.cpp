#include "fast/Water.h"

#include <algorithm>
#include <cmath>
#include <map>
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

void FindShore(WaterFrame& frame) {
    frame.shore.clear();
    if (frame.solid || !GetWaterField().waves) {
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

} // namespace Fast
