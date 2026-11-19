// Fixed updates from frame time (DESIGN.md, Time): `step` seconds each, a system's own (its
// definition's `step`; 1/20 s unless set).
#pragma once

namespace pp
{

class FixedStep
{
public:
    static constexpr float dt = 0.05f;                   // the default step
    static constexpr int   max_updates = 4;              // at the default step, a frame
    static constexpr float max_stall = max_updates * dt; // seconds: past it, time is dropped
    static constexpr float min_step = 1 / 240.f, max_step = 0.1f; // what a definition may set

    // A definition's step as it runs: held to [min_step, max_step]; 0, below or NaN: the default.
    static float usable(float step)
    {
        return step > 0 ? (step < min_step ? min_step : step > max_step ? max_step : step) : dt;
    }

    // Adds a frame's time; returns how many updates of `step` to run now.
    int advance(float frame_dt, float step = dt)
    {
        acc_ += frame_dt > 0 ? frame_dt : 0;
        if (acc_ > static_cast<double>(max_stall))
        {
            acc_ = max_stall; // a stall drops time
        }
        int n = static_cast<int>(
            (acc_ + 1e-6) / step); // frame times that add up to a step count as one
        acc_ = n * static_cast<double>(step) > acc_ ? 0 : acc_ - n * static_cast<double>(step);
        return n;
    }

    // Seconds since the last update: what drawing smooths over.
    float since_update() const { return static_cast<float>(acc_); }

private:
    double acc_ = 0;
};

} // namespace pp
