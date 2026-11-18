// Fixed updates, 20 a second, from frame time (DESIGN.md, Time).
#pragma once

namespace pp
{

class FixedStep
{
public:
    static constexpr float dt = 0.05f;
    static constexpr int   max_updates = 4; // per frame: a longer stall drops time

    // Adds a frame's time; returns how many updates to run now.
    int advance(float frame_dt)
    {
        acc_ += frame_dt > 0 ? frame_dt : 0;
        if (acc_ > max_updates * static_cast<double>(dt))
        {
            acc_ = max_updates * static_cast<double>(dt); // a stall drops time
        }
        int n = static_cast<int>((acc_ + 1e-6) / dt); // frame times that add up to dt count as dt
        acc_ = n * static_cast<double>(dt) > acc_ ? 0 : acc_ - n * static_cast<double>(dt);
        return n;
    }

    // Seconds since the last update: what drawing smooths over.
    float since_update() const { return static_cast<float>(acc_); }

private:
    double acc_ = 0;
};

} // namespace pp
