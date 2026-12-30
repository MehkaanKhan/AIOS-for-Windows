#include "gui/globe.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace {

constexpr float kPi = 3.14159265f;
constexpr double kFlashMs = 2500;

// The same input always gives the same number from 0 to 1, so nothing jumps between frames.
float random(unsigned seed, unsigned salt) {
    unsigned h = seed * 2654435761u + salt * 40503u + 12345u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    h *= 3266489917u;
    h ^= h >> 16;
    return static_cast<float>(h % 100000) / 100000.0f;
}

}  // namespace

Globe::Point Globe::place(unsigned seed) {
    float z = random(seed, 1) * 1.7f - 0.85f, a = random(seed, 2) * 2 * kPi;  // not at the poles
    float r = std::sqrt(1 - z * z);
    return {r * std::cos(a), z, r * std::sin(a)};
}

Globe::Point Globe::beside(const Point& p, unsigned seed, float distance) {
    Point q{p.x + (random(seed, 3) - 0.5f) * distance, p.y + (random(seed, 4) - 0.5f) * distance, p.z + (random(seed, 5) - 0.5f) * distance};
    float length = std::max(0.001f, std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z));
    return {q.x / length, q.y / length, q.z / length};
}

void Globe::update(const std::vector<ProcessRow>& all, double nowMs) {
    if (all.empty()) {  // no worker, so nothing is known
        lights_.clear();
        first_ = true;
        return;
    }
    std::set<DWORD> running;
    for (const ProcessRow& p : all) {
        running.insert(p.pid);
        auto it = lights_.find(p.pid);
        if (it != lights_.end() && it->second.name == p.name && it->second.ended < 0) continue;
        Light light;
        light.parent = p.parent;
        light.name = p.name;
        light.born = first_ ? -kFlashMs : nowMs;
        // A child is placed near its parent, so families form clusters.
        auto parent = lights_.find(p.parent);
        light.at = parent != lights_.end() && p.parent != p.pid ? beside(parent->second.at, p.pid, 0.85f) : place(p.pid);
        lights_[p.pid] = light;
    }
    for (auto it = lights_.begin(); it != lights_.end();) {
        Light& light = it->second;
        if (light.ended < 0 && !running.count(it->first)) light.ended = nowMs;
        if (light.ended >= 0 && nowMs - light.ended > kFlashMs) it = lights_.erase(it);
        else ++it;
    }
    first_ = false;
}

void Globe::draw(Canvas& c, float cx, float cy, float radius, double nowMs, const std::map<DWORD, double>& busy,
                 const std::map<DWORD, std::string>& jobs) const {
    // Stars.
    for (unsigned i = 0; i < 170; ++i) {
        float x = cx + (random(i, 11) - 0.5f) * radius * 6, y = cy + (random(i, 12) - 0.5f) * radius * 3.2f;
        float twinkle = 0.6f + 0.4f * static_cast<float>(std::sin(nowMs / 900 + i));
        float size = 1 + random(i, 13) * 1.4f;
        c.fill({x, y, size, size}, 0xC8D8E8, (0.10f + 0.40f * random(i, 14)) * twinkle);
    }
    c.halo(cx, cy, radius, radius * 0.28f, 0x5B8FB9, 0.9f);
    c.disc(cx, cy, radius, 0x070B0E, 0.93f);
    c.glow(cx - radius * 0.35f, cy - radius * 0.55f, radius * 0.95f, 0x3E6E88, 0.32f);

    const float turn = static_cast<float>(nowMs / 42000 * 2 * kPi), tilt = 0.38f;
    auto project = [&](const Point& p, float& x, float& y) {  // returns the depth: above 0 is in front
        float px = p.x * std::cos(turn) + p.z * std::sin(turn), pz = -p.x * std::sin(turn) + p.z * std::cos(turn);
        float py = p.y * std::cos(tilt) - pz * std::sin(tilt), depth = p.y * std::sin(tilt) + pz * std::cos(tilt);
        x = cx + px * radius;
        y = cy + py * radius;
        return depth;
    };
    // The surface: rows of small dots.
    for (int row = -14; row <= 14; ++row) {
        float latitude = row * kPi / 31, ringSize = std::cos(latitude);
        int count = std::max(6, static_cast<int>(96 * ringSize));
        for (int i = 0; i < count; ++i) {
            float a = 2 * kPi * i / count, x, y;
            float depth = project({ringSize * std::cos(a), std::sin(latitude), ringSize * std::sin(a)}, x, y);
            if (depth > 0) c.fill({x - 0.7f, y - 0.7f, 1.4f, 1.4f}, 0x86B4C4, 0.08f + 0.34f * depth);
        }
    }
    // Lines from parents to children, raised above the surface.
    for (const auto& [pid, light] : lights_) {
        auto parent = lights_.find(light.parent);
        if (parent == lights_.end() || light.parent == pid || light.ended >= 0) continue;
        const Point &a = parent->second.at, &b = light.at;
        float lastX = 0, lastY = 0, lastDepth = 0;
        bool job = jobs.count(pid) != 0;
        for (int i = 0; i <= 6; ++i) {
            float t = i / 6.0f, lift = 1 + 0.10f * std::sin(t * kPi);
            Point p{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
            float length = std::max(0.001f, std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z)) / lift;
            float x, y, depth = project({p.x / length, p.y / length, p.z / length}, x, y);
            if (i > 0 && depth > 0 && lastDepth > 0) c.line(lastX, lastY, x, y, job ? 0x34D399 : 0x4FD1B0, (job ? 0.9f : 0.34f) * depth, job ? 1.4f : 0.8f);
            lastX = x;
            lastY = y;
            lastDepth = depth;
        }
    }
    // The processes.
    for (const auto& [pid, light] : lights_) {
        float x, y, depth = project(light.at, x, y);
        if (depth <= 0.02f) continue;
        float alpha = std::min(1.0f, 0.25f + depth);
        double age = nowMs - light.born;
        if (light.ended >= 0) {  // it ended: a red wave
            float part = static_cast<float>((nowMs - light.ended) / kFlashMs);
            c.glow(x, y, 16, 0xF87171, (1 - part) * alpha);
            c.ring(x, y, 4 + 26 * part, 0xF87171, (1 - part) * alpha, 1.3f);
            continue;
        }
        if (age < kFlashMs) {  // it is new: a white wave
            float part = static_cast<float>(age / kFlashMs);
            c.glow(x, y, 22, 0xFFFFFF, (1 - part) * alpha);
            c.ring(x, y, 4 + 34 * part, 0xBFF5E1, (1 - part) * alpha, 1.5f);
        }
        auto load = busy.find(pid);
        auto job = jobs.find(pid);
        if (job != jobs.end()) {
            Color color = job->second == "suspended" ? 0xFBBF24 : 0x34D399;
            c.glow(x, y, 15, color, 0.8f * alpha);
            c.ring(x, y, 5, color, alpha, 2.4f);
        } else if (load != busy.end() && load->second >= 0.5) {
            float size = 3.5f + std::min(4.0f, static_cast<float>(load->second) * 0.4f);
            c.glow(x, y, size * 3.2f, 0x34D399, 0.6f * alpha);
            c.ring(x, y, size, 0x34D399, alpha, 2.2f);
        } else {
            c.glow(x, y, 7, 0x34D399, 0.45f * alpha);
            c.disc(x, y, 1.9f, 0xCFF5E8, 0.95f * alpha);
        }
        if (depth > 0.35f && (job != jobs.end() || (load != busy.end() && load->second >= 2) || age < kFlashMs)) {
            c.text({x + 9, y - 9, 130, 18}, light.name, {10.5f, 0xDDE7EA, Font::Sans, false, Align::Left, 0.9f * alpha});
        }
    }
}
