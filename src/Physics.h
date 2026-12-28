#pragma once

namespace golf
{
    using Point = RE::NiPoint3;
    constexpr float Radius = 1.35f, BallMeshRadius = 3.5f, CupCaptureRadius = 6.3f;
    constexpr float MaxAimPitch = .72f;
    struct PathSample { Point point; float opacity{1.f}; };
    inline float ShotPitch(unsigned shot)
    {
        const int encoded = int((shot >> 21) & 255);
        return float(encoded >= 128 ? encoded - 256 : encoded) * (MaxAimPitch / 127.f);
    }
    constexpr float Area = 4096.0f;
    constexpr float Step = 1.0f / 90.0f;
    constexpr float Gravity = 630.0f;
    constexpr float ContactSkin = .042f, MinSupportNormal = .57f;
    struct Hit { float fraction; Point normal; };
    enum class Outcome : unsigned { Moving, Rest, Cup, Outside, Invalid };
    struct BallFlight
    {
        Point point, velocity;
        float age{}, slow{};
        Outcome result{Outcome::Moving};
        RE::NiMatrix3 rotation{};
        Point spin{};
        bool trackSpin{};
        unsigned impacts{};
    };

    inline Point Horizontal(float yaw) { return {std::sin(yaw), std::cos(yaw), 0}; }

    inline RE::NiMatrix3 AlignDirection(Point from, Point to)
    {
        RE::NiMatrix3 rotation;
        if (from.Length() < .001f || to.Length() < .001f) return rotation;
        from = from / from.Length();
        to = to / to.Length();
        const auto cosine = std::clamp(from.Dot(to), -1.f, 1.f);
        auto axis = from.Cross(to);
        if (axis.Length() < .001f) {
            if (cosine >= 0) return rotation;
            axis = from.Cross(std::abs(from.z) < .8f ? Point{0,0,1} : Point{1,0,0});
        }
        // NiMatrix3::MakeRotation uses the opposite sign from the cross product.
        rotation.MakeRotation(-std::acos(cosine), axis / axis.Length());
        return rotation;
    }

    inline BallFlight Launch(Point start, unsigned shot)
    {
        const auto angle = static_cast<float>(shot & 4095) * (2 * std::numbers::pi_v<float> / 4096);
        const auto power = static_cast<float>((shot >> 12) & 255) / 255;
        const bool putter = (shot & (1 << 20)) != 0;
        const auto pitch = ShotPitch(shot);
        const auto loft = std::clamp((putter ? 0.f : std::atan(.48f)) + pitch, -.28f, 1.14f);
        const auto baseSpeed = ((putter ? 230.f : 1170.f) * power + 3.f) * (putter ? 1.f : std::hypot(1.f, .48f));
        const auto speed = baseSpeed * (1.f - .38f * std::max(0.f, pitch) / MaxAimPitch);
        auto velocity = Horizontal(angle) * (speed * std::cos(loft));
        velocity.z = speed * std::sin(loft);
        return {start, velocity};
    }

    template <class Cast>
    void Advance(BallFlight& ball, Point tee, Point cup, Cast&& cast)
    {
        if (ball.result != Outcome::Moving) return;
        ball.age += Step;
        ball.velocity.z -= Gravity * Step;
        ball.velocity *= 1.0f - (0.045f + ball.velocity.Length() * 0.00022f) * Step;
        const auto start = ball.point;
        auto delta = ball.velocity * Step;
        const auto distance = delta.Length();
        if (distance > 0.0001f) {
            const auto direction = delta / distance;
            auto best = 1.0f;
            Point normal{};
            // Sample the leading surface and its rim to catch supports and glancing contacts.
            const std::array offsets{direction * Radius, Point{0, 0, -Radius},
                Point{Radius, 0, 0}, Point{-Radius, 0, 0}, Point{0, Radius, 0}, Point{0, -Radius, 0},
                Point{0, 0, Radius}};
            for (const auto& offset : offsets) {
                if (const auto hit = cast(start + offset, start + offset + delta);
                    hit && hit->fraction < best && ball.velocity.Dot(hit->normal) < 0) {
                    best = hit->fraction;
                    normal = hit->normal;
                }
            }
            if (delta.z < 0 && normal.z < MinSupportNormal) {
                // Probe at the destination as well so a bottom ray starting on a seam cannot miss the next floor triangle.
                const auto end = start + delta;
                const Point from{end.x,end.y,start.z + Radius};
                const auto to = end - Point{0,0,Radius / MinSupportNormal + ContactSkin};
                if (const auto floor = cast(from, to); floor && floor->normal.z >= MinSupportNormal) {
                    const auto plane = from + (to - from) * floor->fraction;
                    const auto approach = delta.Dot(floor->normal);
                    const auto clearance = (start - plane).Dot(floor->normal) - Radius;
                    if (approach < 0 && clearance >= -.10f) {
                        const auto fraction = std::max(0.f, -clearance / approach);
                        if (fraction < best) {
                            best = fraction;
                            normal = floor->normal;
                        }
                    }
                }
            }
            ball.point += delta * best;
            if (best < 1) {
                ball.point += normal * ContactSkin;
                const auto incoming = ball.velocity.Dot(normal);
                const auto tangent = ball.velocity - normal * incoming;
                const auto bounce = incoming < -49 ? -incoming * (normal.z > 0.6f ? 0.36f : 0.53f) : 0;
                if (bounce > 0 || normal.z <= .6f) ++ball.impacts;
                const auto drag = normal.z > 0.6f ? 100.0f * Step : 0.18f * tangent.Length();
                const auto speed = tangent.Length();
                ball.velocity = normal * bounce;
                if (speed > drag) ball.velocity += tangent * ((speed - drag) / speed);
                if (ball.trackSpin) {
                    const auto rolling = normal.Cross(ball.velocity) / Radius;
                    const auto blend = normal.z > .6f && bounce == 0 ? .48f : .24f;
                    ball.spin += (rolling - ball.spin) * blend;
                }
            }
        }
        if (ball.trackSpin) {
            const auto speed = ball.spin.Length();
            if (speed > .001f) {
                RE::NiMatrix3 turn;
                turn.MakeRotation(-speed * Step, ball.spin / speed);
                ball.rotation = turn * ball.rotation;
                ball.spin *= 1.f - .28f * Step;
            }
        }

        const auto roll = ball.point - start;
        const auto relative = cup - start;
        const auto horizontalMotion = roll.x * roll.x + roll.y * roll.y;
        const auto nearest = horizontalMotion > 0 ? std::clamp((relative.x * roll.x + relative.y * roll.y) / horizontalMotion, 0.0f, 1.0f) : 0;
        const auto atCup = start + roll * nearest - cup;
        const auto miss = std::hypot(atCup.x, atCup.y);
        const auto captureSpeed = std::lerp(185.f, 128.f, std::clamp(miss / CupCaptureRadius, 0.f, 1.f));
        if (miss <= CupCaptureRadius && atCup.z >= -.5f && atCup.z <= Radius + 2.8f &&
            ball.velocity.z < 45.f && ball.velocity.Length() <= captureSpeed) {
            ball.point = cup + Point{0, 0, -Radius};
            ball.result = Outcome::Cup;
        } else if (ball.point.z < std::min(tee.z, cup.z) - 340) {
            ball.result = Outcome::Invalid;
        } else if (ball.point.GetDistance(tee) > Area) {
            ball.result = Outcome::Outside;
        } else {
            ball.slow = ball.velocity.Length() < 5 ? ball.slow + Step : 0;
            if (ball.slow > 0.24f || ball.age >= 14.0f) {
                const auto from = ball.point + Point{0,0,Radius + .5f};
                const auto to = ball.point - Point{0,0,Radius / MinSupportNormal + .75f};
                ball.result = Outcome::Invalid;
                if (const auto support = cast(from, to); support && support->normal.z >= MinSupportNormal &&
                    ball.velocity.Length() < 22) {
                    const auto floor = from + (to - from) * support->fraction;
                    const auto clearance = (ball.point.z - floor.z) * support->normal.z;
                    if (clearance >= Radius - .35f && clearance <= Radius + .55f) {
                        ball.point.z = floor.z + (Radius + ContactSkin) / support->normal.z;
                        ball.result = Outcome::Rest;
                    }
                }
            }
        }
    }

    template<class Cast>
    bool HasEscape(Point lie, Point tee, Point cup, Cast&& cast)
    {
        constexpr float tau = 2.f * std::numbers::pi_v<float>;
        for (unsigned i = 0; i < 12; ++i) {
            const auto dir = Horizontal(i * tau / 12.f);
            for (const float loft : {0.f, .48f}) {
                BallFlight probe{lie, dir * (loft > 0 ? 410.f : 210.f)};
                probe.velocity.z = probe.velocity.Length() * loft;
                for (unsigned step = 0; step < 65 && probe.result == Outcome::Moving; ++step) {
                    const auto before = probe.point;
                    Advance(probe, tee, cup, cast);
                    if (probe.result == Outcome::Cup) return true;
                    // A ray from the far side catches exits through backfaces that the normal sweep can miss.
                    if (const auto wall = cast(probe.point, before);
                        wall && (std::abs(wall->normal.z) < .68f || probe.point.z > before.z)) break;
                    if (probe.result != Outcome::Invalid && probe.result != Outcome::Outside &&
                        std::hypot(probe.point.x - lie.x, probe.point.y - lie.y) > 64.f) return true;
                }
            }
        }
        return false;
    }
}
