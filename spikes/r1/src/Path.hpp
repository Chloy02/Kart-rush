#pragma once

#include <raylib.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace r1 {

// Closed Catmull-Rom loop in the XZ plane, resampled by arc length so karts
// move at a constant speed.
class LoopPath {
public:
    void build(const std::vector<Vector2>& control, float step = 0.5f)
    {
        pts_.clear();
        cum_.clear();
        const size_t n = control.size();
        for (size_t i = 0; i < n; i++) {
            const Vector2 p0 = control[(i + n - 1) % n], p1 = control[i];
            const Vector2 p2 = control[(i + 1) % n], p3 = control[(i + 2) % n];
            const float seg = std::hypot(p2.x - p1.x, p2.y - p1.y);
            const int steps = std::max(2, static_cast<int>(seg / step));
            for (int k = 0; k < steps; k++) {
                const float t = static_cast<float>(k) / static_cast<float>(steps);
                pts_.push_back(catmull(p0, p1, p2, p3, t));
            }
        }
        float total = 0.0f;
        cum_.push_back(0.0f);
        for (size_t i = 1; i <= pts_.size(); i++) {
            const Vector2 a = pts_[i - 1], b = pts_[i % pts_.size()];
            total += std::hypot(b.x - a.x, b.y - a.y);
            cum_.push_back(total);
        }
        length_ = total;
    }

    float length() const { return length_; }

    Vector2 at(float s) const
    {
        s = std::fmod(s, length_);
        if (s < 0.0f) s += length_;
        const auto it = std::upper_bound(cum_.begin(), cum_.end(), s);
        const size_t i = static_cast<size_t>(std::max<std::ptrdiff_t>(1, it - cum_.begin())) - 1;
        const float span = cum_[i + 1] - cum_[i];
        const float t = span > 0.0f ? (s - cum_[i]) / span : 0.0f;
        const Vector2 a = pts_[i], b = pts_[(i + 1) % pts_.size()];
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
    }

    // Distance from p to the sampled polyline (good enough for keep-out tests).
    float distanceTo(Vector2 p) const
    {
        float best = 1e9f;
        for (size_t i = 0; i < pts_.size(); i++) {
            const Vector2 a = pts_[i], b = pts_[(i + 1) % pts_.size()];
            const float dx = b.x - a.x, dz = b.y - a.y;
            const float len2 = dx * dx + dz * dz;
            float t = len2 > 0.0f ? ((p.x - a.x) * dx + (p.y - a.y) * dz) / len2 : 0.0f;
            t = std::clamp(t, 0.0f, 1.0f);
            best = std::min(best, std::hypot(a.x + dx * t - p.x, a.y + dz * t - p.y));
        }
        return best;
    }

private:
    static Vector2 catmull(Vector2 p0, Vector2 p1, Vector2 p2, Vector2 p3, float t)
    {
        const float t2 = t * t, t3 = t2 * t;
        auto f = [&](float a, float b, float c, float d) {
            return 0.5f * ((2.0f * b) + (-a + c) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t2 + (-a + 3.0f * b - 3.0f * c + d) * t3);
        };
        return {f(p0.x, p1.x, p2.x, p3.x), f(p0.y, p1.y, p2.y, p3.y)};
    }

    std::vector<Vector2> pts_;
    std::vector<float> cum_;
    float length_ = 0.0f;
};

} // namespace r1
