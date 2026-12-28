
namespace golf
{
    RE::NiCamera* SceneCamera()
    {
        const auto* camera = RE::PlayerCamera::GetSingleton();
        if (camera && camera->cameraRoot) {
            for (const auto& child : camera->cameraRoot->GetChildren()) {
                if (auto* lens = child ? netimmerse_cast<RE::NiCamera*>(child.get()) : nullptr) return lens;
            }
        }
        return RE::Main::WorldRootCamera();
    }

    bool AimRay(Point& eye, Point& ray)
    {
        if (game.phase == Stage::Tee || game.phase == Stage::Cup) {
            auto* camera = RE::PlayerCamera::GetSingleton();
            if (camera && camera->IsInFreeCameraMode()) {
                const auto* state = static_cast<RE::FreeCameraState*>(camera->currentState.get());
                const auto forward = Horizontal(state->rotation.y);
                eye = state->translation;
                ray = forward * std::cos(state->rotation.x) + Point{0,0,-std::sin(state->rotation.x)};
                return true;
            }
        }
        auto* lens = SceneCamera();
        return lens && lens->WindowPointToRay(1000, 1000, eye, ray, 2000, 2000);
    }

    bool PlacementValid(Point point, bool tee)
    {
        if ((Online() && point.GetDistance(game.anchor) > BridgeRadius - 1.f) || (!tee &&
            (point.GetDistance(game.tee) < 110 || point.GetDistance(game.tee) > Area))) return false;
        for (const auto offset : {Point{8,0,0}, Point{-8,0,0}, Point{0,8,0}, Point{0,-8,0}}) {
            const auto support = Ground(point + offset, 7, 8);
            if (!support || std::abs(support->z - point.z) > 4.5f) return false;
        }
        return Stand(point, {1, 0, 0}, 25).has_value();
    }

    void DrawPlacement(float dt)
    {
        Point eye{}, ray{};
        static Clock::time_point nextPreview;
        static Stage lastStage = Stage::Idle;
        if (lastStage != game.phase) nextPreview = {};
        lastStage = game.phase;
        const bool sample = DiagnosticSample(nextPreview);
        const auto* camera = RE::PlayerCamera::GetSingleton();
        const auto* lens = SceneCamera();
        const bool wasVisible = game.placementHit;
        game.teePickValid = game.placementHit = false;
        if (AimRay(eye, ray)) {
            ray = Unit(ray) * 2600.0f;
            if (sample) SKSE::log::debug("[golf-preview] phase={} tfc={} lens={} eye={} ray={} anchor={}",
                unsigned(game.phase), camera && camera->IsInFreeCameraMode(), fmt::ptr(lens), XYZ(eye), XYZ(ray), XYZ(game.anchor));
            if (const auto hit = Cast(eye, eye + ray)) {
                const auto target = eye + ray * hit->fraction;
                const auto blend = 1.f - std::exp(-18.f * dt);
                const auto previous = game.candidate;
                game.candidate = wasVisible ? previous + (target - previous) * blend : target;
                game.placementHit = true;
                if (const auto support = Ground(game.candidate, 9.f, 12.f)) {
                    game.groundedCandidate = *support;
                    game.candidate.z = wasVisible ? std::lerp(previous.z, support->z, blend) : support->z;
                    game.teePickValid = std::abs(game.candidate.z - support->z) < 1.f &&
                        hit->normal.z > .70f && PlacementValid(*support, game.phase == Stage::Tee);
                }
                if (sample) SKSE::log::debug("[golf-preview] hit fraction={:.3f} normal={} candidate={} valid={}",
                    hit->fraction, XYZ(hit->normal), XYZ(game.candidate), game.teePickValid);
                return;
            }
            if (sample) SKSE::log::debug("[golf-preview] terrain ray missed; hiding preview");
        } else if (sample) SKSE::log::debug("[golf-preview] aim ray unavailable; hiding preview");
    }

    void SetFreeView(Point target, Point desired, float dt)
    {
        auto* camera = RE::PlayerCamera::GetSingleton();
        if (!FreeCamera(true) || !camera || !camera->currentState) return;
        auto* state = static_cast<RE::FreeCameraState*>(camera->currentState.get());
        const auto eye = target + Point{0, 0, 12};
        if (const auto hit = Cast(eye, desired)) desired = eye + (desired - eye) * std::max(.03f, hit->fraction - .08f);
        const auto blend = 1.f - std::exp(-5.f * dt);
        state->translation += (desired - state->translation) * blend;
        if (!game.followTarget) game.followTarget = target;
        *game.followTarget += (target - *game.followTarget) * (1.f - std::exp(-9.f * dt));
        const auto look = *game.followTarget - state->translation;
        const auto pitch = std::atan2(-look.z, std::hypot(look.x, look.y));
        const auto yaw = std::atan2(look.x, look.y);
        state->rotation.x = std::lerp(state->rotation.x, pitch, blend);
        state->rotation.y += std::remainder(yaw - state->rotation.y, Tau) * blend;
        state->verticalDirection = 0;
        camera->rotationInput = {};
        camera->translationInput = {};
    }

    void SetAimView(float dt)
    {
        const auto ball = game.seats[game.side].ball + Point{0,0,BallVisualLift};
        if (game.overhead) {
            const auto line = game.cup - ball;
            const auto span = std::hypot(line.x, line.y);
            const auto side = span > .01f ? Point{line.y / span, -line.x / span, 0} : Point{0,-1,0};
            const auto center = (ball + game.cup) * .5f;
            const auto height = std::max(140.f, span * .92f + 45.f);
            SetFreeView(center, center + side * (height * .20f) + Point{0,0,height}, dt);
            return;
        }
        const auto distance = game.aimZoom;
        const auto orbit = std::clamp(.57f - game.aimPitch * .65f, .09f, 1.14f);
        SetFreeView(ball + Point{0,0,distance * .13f},
            ball - Horizontal(game.yaw) * (distance * std::cos(orbit)) + Point{0,0,distance * std::sin(orbit)}, dt);
    }

    void RequestClose(unsigned code, bool final = false);
    void StartHole();
    void CompleteShot(Outcome outcome, Point position);
    void Handle(Kind kind, unsigned data);

    void EnterAim()
    {
        game.yaw = std::atan2(game.cup.x - game.seats[game.side].ball.x, game.cup.y - game.seats[game.side].ball.y);
        game.putt = game.seats[game.side].ball.GetDistance(game.cup) < 145;
        game.armed = false;
        game.strength = .15f;
        game.trajectory.clear();
        game.aimSent = game.remoteSwingAt = game.aimStickUntil = {};
        game.clubAngle = game.clubSpeed = 0;
        game.clubYaw = game.yaw;
        game.lastAimPacket = 0;
        game.previewSamples.clear();
        game.previewTarget.clear();
        game.previewAt = {};
        game.previewSteps = game.cpuAttempt = 0;
        game.cpuTrials.clear();
        game.cpuBestCost = std::numeric_limits<float>::max();
        game.clubVisual.reset();
        game.resultSeen = game.commitSeen = false;
        game.skip = game.otherSkip = false;
        game.followTarget.reset();
        Change(Stage::Aim);
        SetAimView(.06f);
    }

    bool FindSeats()
    {
        const auto ball = game.seats[game.side].ball;
        const auto delta = game.cup - ball;
        const auto line = std::hypot(delta.x, delta.y) > .01f ? Unit({delta.x, delta.y, 0}) : Horizontal(game.yaw);
        const Point across{line.y, -line.x, 0};
        const auto stance = Unit(across - line * .38f);
        constexpr std::array distances{200.f, 160.f, 120.f, 80.f, 40.f};
        for (const auto distance : distances) {
            const auto first = Stand(ball, stance, distance, {}, true);
            if (!first) continue;
            const auto opposite = Unit(Point{ball.x - first->x, ball.y - first->y, 0});
            for (const auto otherDistance : distances) {
                if (const auto other = Stand(ball, opposite, otherDistance, first, true)) {
                    game.stand = *first;
                    game.nearStand = *other;
                    return true;
                }
            }
        }
        return false;
    }

    void StartTurn()
    {
        game.overhead = false;
        game.aimPitch = 0.f;
        game.remoteShotPitch = 0;
        game.trajectory.clear();
        game.peerReady = game.localReady = game.commitSeen = false;
        game.remoteSwingAt = {};
        if (!FindSeats()) {
            Notice("No safe standing position for this ball.");
            RequestClose(0);
            return;
        }
        const auto destination = Online() && game.localSide != game.side ? game.nearStand : game.stand;
        const auto ball = game.seats[game.side].ball;
        if (!RelocatePlayer(destination, {0, 0, std::atan2(ball.x - destination.x, ball.y - destination.y)})) {
            Notice("The destination cell is unavailable.");
            RequestClose(0);
            return;
        }
        if (game.opponent) SendOpponentTo(game.side == 1 ? game.stand : game.nearStand);
        const auto heading = game.cup - ball;
        game.yaw = std::atan2(heading.x, heading.y);
        game.followTarget.reset();
        Change(Stage::Arrive);
        SetAimView(.06f);
        SKSE::log::debug("Hole {} turn {} revision {} -> ({},{},{})", game.hole + 1, game.side + 1,
            game.revision, destination.x, destination.y, destination.z);
    }

    void CourseModels()
    {
        Model(game.models[TeePin], TeePin, game.tee);
        Point eye{}, ray{};
        const bool hasEye = AimRay(eye, ray);
        const auto flagTop = game.cup + Point{0, 0, 60};
        const auto obstruction = hasEye ? Cast(eye, flagTop) : std::nullopt;
        game.showBeacon = !(game.overhead && (game.phase == Stage::Aim || game.phase == Stage::Swing)) && hasEye && (eye.GetDistance(flagTop) > 850 || (obstruction && obstruction->fraction < .94f));
        if (game.showBeacon) Model(game.models[Beacon], Beacon, game.cup);
        else Show(game.models[Beacon], false);
    }

    void StartCourse()
    {
        if (!PlacementValid(game.tee, true) || !PlacementValid(game.cup, false)) {
            Notice("This course is unavailable on your terrain.");
            RequestClose(0);
            return;
        }
        for (auto& seat : game.seats) {
            seat.ball = game.tee + Point{0, 0, Radius + 3};
            seat.ballRotation = {};
            seat.rejectedShots.clear();
            seat.count = 0;
            seat.soloShots = 0;
            seat.finished = seat.conceded = seat.holed = false;
        }
        game.side = SetupSide();
        Show(game.models[Valid], false);
        Show(game.models[Invalid], false);
        Show(game.models[WhiteBall], false);
        CourseModels();
        StartTurn();
    }

    void SubmitCourse()
    {
        if (auto* camera = RE::PlayerCamera::GetSingleton(); camera && game.placementFov)
            camera->GetRuntimeData2().worldFOV = *game.placementFov;
        game.placementFov.reset();
        game.placementFrustum.reset();
        if (Online()) {
            for (unsigned axis = 0; axis < 3; ++axis) {
                const auto anchor = Axis(game.anchor, axis);
                const auto tee = Encode(Axis(game.tee, axis) - anchor, 14, 2);
                const auto cup = Encode(Axis(game.cup, axis) - anchor, 14, 2);
                Axis(game.tee, axis) = anchor + Decode(tee, 14, 2);
                Axis(game.cup, axis) = anchor + Decode(cup, 14, 2);
                link.Queue(static_cast<Kind>(static_cast<unsigned>(Kind::CourseX) + axis), tee | (cup << 14));
            }
        }
        StartCourse();
    }

    bool CPUCourse()
    {
        const auto origin = Player()->GetPosition();
        const bool indoors = Player()->GetParentCell()->IsInteriorCell();
        for (unsigned i = 0; i < 64; ++i) {
            const auto angle = std::uniform_real_distribution<float>(0, Tau)(randomEngine);
            const auto dir = Horizontal(angle);
            const auto length = std::uniform_real_distribution<float>(indoors ? 112.f : 210.f, indoors ? 360.f : 900.f)(randomEngine);
            const auto tee = Ground(origin + Horizontal(angle + .6f) * (indoors ? 62.f : 108.f), 25, 80);
            if (!tee) continue;
            game.tee = *tee;
            const auto cup = Ground(*tee + dir * length, indoors ? 54.f : 180.f, indoors ? 95.f : 320.f);
            if (cup && PlacementValid(*tee, true) && PlacementValid(*cup, false) && std::abs(cup->z - tee->z) < length * .48f &&
                (!indoors || !Cast(*tee + Point{0,0,18}, *cup + Point{0,0,18}))) {
                game.cup = *cup;
                SubmitCourse();
                return true;
            }
        }
        return false;
    }

    void StartHole()
    {
        game.terrainBits = 0;
        game.showBeacon = false;
        for (auto& model : game.models) Show(model, false);
        ClearProps(game.lobbyProps);
        ClearProps(game.worldProps);
        if (Online() && SetupSide() != game.localSide) {
            Change(Stage::WaitCourse);
            return;
        }
        if (ComputerOpponent() && SetupSide() == 1 && CPUCourse()) return;
        if (ComputerOpponent() && SetupSide() == 1) Notice("CPU found no safe course here. Place this tee and cup.");
        if (!FreeCamera(true)) {
            Notice("Could not enter the placement camera.");
            RequestClose(0);
            return;
        }
        game.placementFov = RE::PlayerCamera::GetSingleton()->GetRuntimeData2().worldFOV;
        if (const auto* lens = SceneCamera()) game.placementFrustum = lens->GetRuntimeData2().viewFrustum;
        game.placementHit = game.teePickValid = false;
        Change(Stage::Tee);
    }

    unsigned EncodeShot(float yaw, float power, bool putter, float pitch = 0.f)
    {
        const auto turns = yaw / Tau - std::floor(yaw / Tau);
        return (static_cast<unsigned>(std::lround(turns * 4096)) & 4095) |
            (static_cast<unsigned>(std::lround(std::clamp(power, 0.f, 1.f) * 255)) << 12) |
            (static_cast<unsigned>(putter) << 20) |
            ((static_cast<unsigned>(std::lround(std::clamp(pitch, -MaxAimPitch, MaxAimPitch) *
                (127.f / MaxAimPitch))) & 255u) << 21);
    }

    auto CellGrid(Point position)
    {
        return std::pair{std::floor(position.x / 4096.f), std::floor(position.y / 4096.f)};
    }

    std::string CellInfo(Point position)
    {
        const auto [x, y] = CellGrid(position);
        auto* cell = CellAt(position);
        return std::format("grid=({:.0f},{:.0f}) cell={:08X} attached={} havok={}", x, y,
            cell ? cell->GetFormID() : 0, cell && cell->IsAttached(), static_cast<const void*>(cell ? cell->GetbhkWorld() : nullptr));
    }

    void AdvanceCourse(BallFlight& flight)
    {
        const auto before = flight.point;
        const bool trace = &flight == &game.flight && spdlog::should_log(spdlog::level::debug);
        unsigned queries{}, hits{};
        if (trace) {
            Advance(flight, game.tee, game.cup, [&](Point from, Point to) {
                ++queries;
                const auto hit = Cast(from, to);
                if (hit) ++hits;
                return hit;
            });
        } else Advance(flight, game.tee, game.cup, Cast);
        if (trace && (flight.result != Outcome::Moving || CellGrid(before) != CellGrid(flight.point))) {
            auto* player = Player();
            auto* physicsCell = player ? player->GetParentCell() : nullptr;
            const auto label = flight.result == Outcome::Outside ? "tee-radius" :
                flight.result == Outcome::Invalid ? "invalid-ground-or-drop" : "none";
            SKSE::log::debug("[golf-cells] step seat={} revision={} result={} reason={} elapsed={:.3f} from={} to={} velocity={} queries={} hits={} physicsCell={:08X} physicsHavok={}",
                game.side + 1, game.revision, unsigned(flight.result), label, flight.age, XYZ(before), XYZ(flight.point),
                XYZ(flight.velocity), queries, hits, physicsCell ? physicsCell->GetFormID() : 0,
                fmt::ptr(physicsCell ? physicsCell->GetbhkWorld() : nullptr));
            SKSE::log::debug("[golf-cells] fromCell=[{}] ballCell=[{}] tee={} [{}] cup={} [{}] anchor={} [{}] teeRange={:.2f}/{:.2f} anchorDistance={:.2f}",
                CellInfo(before), CellInfo(flight.point), XYZ(game.tee), CellInfo(game.tee), XYZ(game.cup), CellInfo(game.cup),
                XYZ(game.anchor), CellInfo(game.anchor), flight.point.GetDistance(game.tee), Area,
                flight.point.GetDistance(game.anchor));
        }
    }

    bool PlayableLie(Point lie, Point approach)
    {
        return Stand(lie, approach, 25).has_value() && HasEscape(lie, game.tee, game.cup, Cast);
    }

    std::optional<unsigned> PlanCPU()
    {
        const auto ball = game.seats[game.side].ball;
        const auto delta = game.cup - ball;
        const auto distance = std::hypot(delta.x, delta.y);
        const auto yaw = std::atan2(delta.x, delta.y);
        const auto shotAt = [&](float offset, float power, bool putter) {
            game.cpuTrials.push_back(EncodeShot(yaw + offset, power, putter));
        };
        if (game.cpuTrials.empty()) {
            game.cpuBest = EncodeShot(yaw, .5f, false);
            const auto putt = std::clamp(std::sqrt(std::max(1.f, distance * 205.f + delta.z * 2.f * Gravity)) / 230.f, .07f, 1.f);
            const auto iron = std::clamp(std::sqrt(distance * Gravity / .78f) / 1170.f +
                std::max(0.f, delta.z) / std::max(140.f, distance) * .23f, .055f, 1.f);
            // Alternate clubs so elevation and short obstacles are considered from the start.
            for (const float offset : {0.f, -.045f, .045f, -.14f, .14f, -.34f, .34f, -.65f, .65f}) {
                for (const float scale : {.83f, 1.f, 1.19f, .60f, 1.5f, .40f}) {
                    shotAt(offset, putt * scale, true);
                    shotAt(offset, iron * scale, false);
                }
            }
        }
        const auto shot = game.cpuTrials[game.cpuAttempt++];
        auto flight = Launch(ball, shot);
        auto nearCup = std::numeric_limits<float>::max();
        while (flight.result == Outcome::Moving) {
            AdvanceCourse(flight);
            if (flight.velocity.Length() < 175.f)
                nearCup = std::min(nearCup, flight.point.GetDistance(game.cup));
        }
        if (flight.result == Outcome::Cup) return shot;
        float cost = flight.point.GetDistance(game.cup) + std::min(nearCup, 100.f) * .30f;
        const auto dir = Horizontal(yaw);
        if (flight.result != Outcome::Rest || (cost < game.cpuBestCost && !PlayableLie(flight.point, {dir.y,-dir.x,0})))
            cost += 5000.f;
        const auto& rejected = game.seats[game.side].rejectedShots;
        if (cost < game.cpuBestCost && std::ranges::find(rejected, shot) == rejected.end()) {
            game.cpuBestCost = cost;
            game.cpuBest = shot;
        }
        if (game.cpuAttempt == game.cpuTrials.size() && game.cpuTrials.size() == 108 && game.cpuBestCost < 5000.f) {
            const auto best = game.cpuBest;
            const auto angle = float(best & 4095) * Tau / 4096.f - yaw;
            const auto power = float((best >> 12) & 255) / 255.f;
            for (const float offset : {-.025f, -.012f, -.005f, 0.f, .005f, .012f, .025f})
                for (const float change : {-.06f, -.027f, -.010f, .010f, .027f, .06f})
                    shotAt(angle + offset, power + change, (best & (1u << 20)) != 0);
        }
        if (game.cpuAttempt == game.cpuTrials.size()) return game.cpuBest;
        return {};
    }

    void Preview(float dt)
    {
        const auto shot = EncodeShot(game.yaw, game.strength, game.putt, game.overhead ? 0.f : game.aimPitch);
        const auto now = Clock::now();
        auto& flight = game.previewFlight;
        if (game.previewSamples.empty() ||
            (flight.result != Outcome::Moving && shot != game.previewShot && now >= game.previewAt)) {
            game.previewShot = shot;
            flight = Launch(game.seats[game.side].ball, shot);
            game.previewSteps = 0;
            game.previewSamples.assign(1, {flight.point, 1.f});
            game.previewAt = now + 40ms;
        }
        for (unsigned i = 0; i < 360 && flight.result == Outcome::Moving; ++i) {
            AdvanceCourse(flight);
            const PathSample sample{flight.point, std::max(.12f, std::pow(.62f, float(flight.impacts)))};
            if (++game.previewSteps % 2 == 0) game.previewSamples.push_back(sample);
            if (flight.result != Outcome::Moving) {
                // Keep the terminal point on the fixed time grid even if the last step was odd.
                if (game.previewSteps % 2 != 0) game.previewSamples.push_back(sample);
                game.previewTarget = game.previewSamples;
            }
        }

        const auto& target = game.previewTarget;
        auto& displayed = game.trajectory;
        if (target.empty()) return;
        if (displayed.empty()) {
            displayed = target;
            return;
        }
        // Match samples by time. Pad the shorter path with its endpoint so the tail can grow or shrink smoothly.
        const auto count = std::max(displayed.size(), target.size());
        const auto end = displayed.back();
        displayed.resize(count, end);
        const auto blend = 1.f - std::exp(-30.f * dt);
        for (std::size_t i = 0; i < count; ++i) {
            const auto& sample = target[std::min(i, target.size() - 1)];
            const auto delta = sample.point - displayed[i].point;
            displayed[i].point = delta.Dot(delta) < .0025f ? sample.point : displayed[i].point + delta * blend;
            displayed[i].opacity = std::lerp(displayed[i].opacity, sample.opacity, blend);
        }
        while (displayed.size() > target.size() && displayed.back().point == target.back().point &&
            displayed[displayed.size() - 2].point == target.back().point)
            displayed.pop_back();
    }

    void StartFlight(unsigned shot)
    {
        const auto start = game.seats[game.side].ball;
        game.chosenShot = shot;
        game.putt = (shot & (1u << 20)) != 0;
        game.yaw = float(shot & 4095) * Tau / 4096.f;
        game.flightOrigin = start;
        game.ballTrail.clear();
        game.ballTrail.push_back(start);
        game.flight = Launch(start, shot);
        game.flight.trackSpin = true;
        game.flight.rotation = game.seats[game.side].ballRotation;
        game.flight.spin = game.flight.velocity.Cross({0,0,1}) * (.06f / Radius);
        game.flightAccumulator = 0;
        game.trajectory.clear();
        game.cameraAngle = 0;
        game.followTarget.reset();
        game.localReady = game.peerReady = false;
        FreeCamera(true);
        Change(Stage::Flight);
        if (spdlog::should_log(spdlog::level::debug))
            SKSE::log::debug("[golf-cells] launch revision={} ball={} [{}] tee={} [{}] cup={} [{}] anchor={} [{}]",
                game.revision, XYZ(start), CellInfo(start), XYZ(game.tee), CellInfo(game.tee),
                XYZ(game.cup), CellInfo(game.cup), XYZ(game.anchor), CellInfo(game.anchor));
        SKSE::log::debug("Flight begin turn={} revision={} parameters={}", game.side + 1, game.revision, shot);
    }

    float SwingAngle(float time, bool putter, float power)
    {
        const auto amplitude = (putter ? .40f : 1.34f) * (.53f + .47f * power);
        return time < .38f ? -amplitude * std::sin(time / .38f * 1.5708f) :
            -amplitude * std::cos((time - .38f) / .34f * 3.14159f);
    }

    void BeginLocalSwing(unsigned shot, bool charged = false, bool rising = false)
    {
        game.chosenShot = shot;
        game.putt = (shot & (1u << 20)) != 0;
        const auto power = float((shot >> 12) & 255) / 255.f;
        game.strokeAngle = charged ? game.clubAngle : ChargeAngle(game.putt, power);
        game.strokeSpeed = charged ? std::clamp(game.clubSpeed, -2.f, 2.f) : 0.f;
        if (charged && (rising ? game.strokeSpeed >= 0.f : game.strokeSpeed <= 0.f))
            game.strokeSpeed = ChargeAngle(game.putt, rising ? .78f : -.78f);
        game.yaw = static_cast<float>(shot & 4095) * Tau / 4096;
        game.trajectory.clear();
        game.viewOrbit = 0;
        Change(Stage::Swing);
        if (Online()) {
            const auto yaw = (shot & 4095) >> 5;
            const auto wirePower = (shot >> 12) & 255;
            link.Queue(Kind::Ready, SwingPreviewFlag | ContinuousStrokeFlag | (rising ? StrokeRisingFlag : 0u) |
                game.revision | (wirePower << 7) | (unsigned(game.putt) << 15) | (yaw << 16));
        }
    }

    void CommitLocalSwing()
    {
        if (Online()) {
            if (const auto pitch = (game.chosenShot >> 21) & 255u)
                link.Queue(Kind::Ready, ShotPitchFlag | game.revision | (pitch << 8));
            link.Queue(Kind::Shot, (game.chosenShot & 0x1fffff) | (game.revision << 21));
        }
        game.commitSeen = true;
        StartFlight(game.chosenShot);
    }

    void SendResult(Outcome outcome, Point p)
    {
        const auto delta = p - game.tee;
        const auto axis = [](float value) { return Encode(std::clamp(value, -4096.f, 4095.5f), 14, 2); };
        const auto x = axis(delta.x), y = axis(delta.y), z = axis(delta.z);
        link.Queue(Kind::ResultPosition, x | (y << 14));
        link.Queue(Kind::Result, z | (static_cast<unsigned>(outcome) << 14) | (game.revision << 17));
    }

    void CompleteShot(Outcome outcome, Point position)
    {
        if (game.resultSeen) return;
        game.resultSeen = true;
        auto& seat = game.seats[game.side];
        seat.ball = game.flightOrigin;
        if (outcome == Outcome::Invalid && !FindSeats()) {
            RequestClose(0);
            return;
        }
        const bool solo = game.seats[game.side ^ 1].conceded;
        const bool soloExhausted = solo && ++seat.soloShots >= SoloLimit;
        game.replayShot = outcome == Outcome::Invalid && !soloExhausted;
        if (game.replayShot && ComputerTurn()) seat.rejectedShots.push_back(game.chosenShot);
        if (outcome != Outcome::Invalid) {
            seat.rejectedShots.clear();
            seat.holed = outcome == Outcome::Cup;
            const auto strokes = seat.count + (outcome == Outcome::Outside ? 2u : 1u);
            seat.count = solo ? strokes : std::min(Limit, strokes);
            seat.finished = seat.holed || (solo ? soloExhausted : seat.count >= Limit);
        }
        if (outcome == Outcome::Rest || outcome == Outcome::Cup) {
            seat.ball = position;
            seat.ballRotation = game.flight.rotation;
        }
        if (soloExhausted) seat.finished = true;
        game.clubVisual.reset();
        game.flight.point = seat.ball;
        if (outcome == Outcome::Outside) Notice("Out of bounds. One-stroke penalty.");
        if (game.replayShot) Notice(ComputerOpponent() && game.side == 1 && !ComputerTurn() ?
            "The CPU could not clear this lie. Replay its shot manually." :
            "Ball recovery. Replay from the previous position.");
        SKSE::log::debug("Shot settled revision={} outcome={} strokes={}", game.revision, static_cast<unsigned>(outcome), seat.count);
        Change(Stage::Cinema);
    }

    void NextTurn()
    {
        game.revision = game.revision % 127 + 1;
        if (std::exchange(game.replayShot, false)) {
            StartTurn();
            return;
        }
        if (game.seats[0].finished && game.seats[1].finished) {
            auto& one = game.seats[0];
            auto& two = game.seats[1];
            if (one.holed != two.holed) {
                ++(one.holed ? one : two).points;
            } else if (one.conceded == two.conceded && one.count != two.count) {
                ++(one.count < two.count ? one : two).points;
            }
            for (auto& seat : game.seats) {
                seat.scores[game.hole] = seat.count;
            }
            if (++game.hole == game.holeLimit) {
                RequestClose(one.points == two.points ? 0 : one.points > two.points ? 1 : 2, true);
            } else StartHole();
        } else {
            const auto other = game.side ^ 1;
            if (!game.seats[other].finished) game.side = other;
            StartTurn();
        }
    }

    void ConcedeHole()
    {
        auto& seat = game.seats[game.side];
        seat.finished = seat.conceded = true;
        game.armed = false;
        game.clubVisual.reset();
        Notice(std::format("Player {} gave up this hole.", game.side + 1));
        NextTurn();
    }
}
