#pragma once

// Keep at least 80 ms of motion even when rendering thousands of frames per second.
class MotionHistory {
    struct Sample { double t; float p[3]; } samples[16];
    int head = 0, count = 0;
public:
    void Clear() { count = 0; }

    void Track(double now, const float* p) {
        if (count) {
            const Sample& last = samples[head];
            const double dt = now - last.t;
            if (dt <= 0) return;
            const float x = p[0] - last.p[0], y = p[1] - last.p[1], z = p[2] - last.p[2];
            if (dt > 0.25 || x*x + y*y + z*z > 3000.0 * 3000.0 * dt * dt) Clear(); // cut or respawn
            else if (dt < 1.0 / 120) return;
        }
        head = (head + 1) % 16;
        samples[head] = {now, {p[0], p[1], p[2]}};
        if (count < 16) ++count;
    }

    bool Velocity(float* v) const {
        if (count < 3) return false;
        const Sample& a = samples[head];
        int i = 2;
        while (i < count - 1 && a.t - samples[(head - i + 16) % 16].t < 0.08) ++i;
        const Sample& b = samples[(head - i + 16) % 16];
        for (int k = 0; k < 3; ++k) v[k] = float((a.p[k] - b.p[k]) / (a.t - b.t));
        return true;
    }
};
