#pragma once

#include <algorithm>

namespace golf
{
    constexpr float StrokeContact = .32f, StrokeEnd = .66f;

    inline float ChargeAngle(bool putter, float power)
    {
        return -(putter ? .32f : .85f) * power;
    }

    inline float ContinuousSwing(float time, float start, float speed, bool putter, float power)
    {
        const auto exitAngle = (putter ? .34f : 1.05f) * (.55f + .45f * power);
        const auto contactSpeed = exitAngle * 2.f / (StrokeEnd - StrokeContact);
        if (time >= StrokeContact) {
            const auto t = std::clamp((time - StrokeContact) / (StrokeEnd - StrokeContact), 0.f, 1.f);
            return exitAngle * t * (2.f - t);
        }
        const auto t = std::clamp(time / StrokeContact, 0.f, 1.f);
        return (1.f + 2.f * t) * (1.f - t) * (1.f - t) * start +
            t * (1.f - t) * (1.f - t) * (speed * StrokeContact) +
            t * t * (t - 1.f) * (contactSpeed * StrokeContact);
    }
}
