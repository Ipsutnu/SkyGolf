
namespace golf
{
    constexpr unsigned FilmReady = 1u << 25;
    constexpr unsigned ChooseSkip = 1u << 24;
    constexpr unsigned OfferClear = 1u << 26;
    unsigned joinCode{};
    unsigned wagerDraft{};
    unsigned AcceptJoin() { return EncodeJoinAccept(joinCode,game.holeLimit); }
    std::atomic_uint loadedRefund{};
    std::vector<unsigned> loadedProps;

    std::string CharacterName(RE::Actor* actor)
    {
        if (!actor) return {};
        const auto* name = actor->GetDisplayFullName();
        if (!name || !*name) return {};
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name, -1, nullptr, 0)) return name;
        const auto length = MultiByteToWideChar(CP_ACP, 0, name, -1, nullptr, 0);
        if (length < 2) return {};
        std::wstring wide(length, L'\0');
        if (!MultiByteToWideChar(CP_ACP, 0, name, -1, wide.data(), length)) return {};
        const auto bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(), length - 1, nullptr, 0, nullptr, nullptr);
        if (!bytes) return {};
        std::string utf8(bytes, '\0');
        return WideCharToMultiByte(CP_UTF8, 0, wide.data(), length - 1, utf8.data(), bytes, nullptr, nullptr) ? utf8 : std::string{};
    }

    bool ValidName(std::string_view name)
    {
        return !name.empty() && !std::ranges::all_of(name, [](char c) { return c == ' '; }) &&
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0) > 0;
    }

    void SendPlayerName()
    {
        auto name = game.playerNames[game.localSide];
        if (name.size() > NameLimit) {
            auto end = NameLimit;
            while (end && (static_cast<unsigned char>(name[end]) & 0xc0) == 0x80) --end;
            name.resize(end);
        }
        if (!ValidName(name)) return;
        for (std::size_t i = 0; i < name.size(); i += 3)
            link.Queue(Kind::Ready, EncodeNameChunk(std::string_view(name).substr(i,3), i + 3 >= name.size()));
    }

    std::string WinnerName(unsigned side)
    {
        if (Online()) {
            if (!game.playerNames[side].empty()) return game.playerNames[side];
        } else if (game.mode != Mode::Local) {
            if (side == 0) {
                if (const auto name = CharacterName(Player()); !name.empty()) return name;
            } else {
                return game.opponentName.empty() ? "CPU" : game.opponentName;
            }
        }
        return std::format("Player {}", side + 1);
    }

    void End(unsigned winner, bool final)
    {
        game.remoteSwingAt = {};
        game.clubVisual.reset();
        Settle(winner);
        Release(true);
        for (auto& model : game.models) Show(model, false);
        ClearProps(game.lobbyProps);
        ClearProps(game.worldProps);
        game.showBeacon = false;
        game.trajectory.clear();
        game.closing = true;
        game.closingCode = winner;
        Change(Stage::Finished);
        game.deadline = Clock::now() + (final ? 22s : 5s);
    }

    void RequestClose(unsigned winner, bool final)
    {
        if (game.closing) return;
        game.remoteSwingAt = {};
        Release(true);
        game.clubVisual.reset();
        game.trajectory.clear();
        if (Online() && link.peer) {
            if (!game.host && final) {
                Change(Stage::Finished);
                game.deadline = Clock::now() + 90s;
                return;
            }
            const auto code = winner | (final ? FinalFlag : 0);
            link.Queue(Kind::Ready, CloseFlag | code);
            if (game.host) {
                game.closing = true;
                game.closingCode = code;
                Change(Stage::Finished);
                game.deadline = Clock::now() + 18s;
                return;
            }
            End(winner, final);
            return;
        }
        End(winner, final);
    }

    void Forfeit()
    {
        if (game.phase == Stage::Idle) return;
        const bool funded = Online() && game.reserved && game.otherReserved;
        RequestClose(funded ? (game.localSide ^ 1) + 1 : 0);
    }

    void StartMatch()
    {
        Acquire();
        if (game.lookBlocked) {
            RE::ControlMap::GetSingleton()->ToggleControls(Flag::kLooking, true, false);
            game.lookBlocked = false;
        }
        game.starter = Online() ? link.session & 1 : std::uniform_int_distribution<unsigned>(0, 1)(randomEngine);
        game.hole = 0;
        game.revision = 1;
        StartHole();
    }

    void TryWager()
    {
        if (game.phase != Stage::Wager) return;
        if (!game.reserved && game.localOffer && game.remoteOffer && *game.localOffer == *game.remoteOffer) {
            if (!Reserve(WagerGold(*game.localOffer))) {
                Notice("You no longer have enough gold.");
                game.localOffer.reset();
                link.Queue(Kind::Offer, OfferClear);
                return;
            }
            link.Queue(Kind::Fund, *game.localOffer);
        }
        if (game.reserved && game.otherReserved) {
            StartMatch();
        }
    }

    void ApplyOffer(unsigned choice)
    {
        if (game.phase != Stage::Wager || game.reserved) return;
        game.localOffer = EncodeWager(choice, game.holeLimit);
        link.Queue(Kind::Offer, *game.localOffer);
        TryWager();
    }

    void Handle(Kind kind, unsigned data)
    {
        if (kind == Kind::Ready && (data & CloseFlag)) {
            auto winner = data & 3;
            const bool final = (data & FinalFlag) != 0;
            if (winner > 2 || !game.reserved || !game.otherReserved) winner = 0;
            if (game.host && (final || winner == 2)) return;
            if (!game.refunded) End(winner, final);
            return;
        }
        if (game.closing) return;
        if (kind == Kind::Ready && (data & NamePacket) == NamePacket) {
            if (game.phase == Stage::Wager) {
                AppendNameChunk(game.incomingName, data);
                if (data & NameLast) {
                    if (ValidName(game.incomingName)) game.playerNames[game.localSide ^ 1] = game.incomingName;
                    game.incomingName.clear();
                }
            }
            return;
        }
        switch (kind) {
        case Kind::Offer:
            if (game.phase == Stage::Wager && ValidWager(data) && WagerHoles(data) == game.holeLimit) {
                game.remoteOffer = data;
                TryWager();
            } else if (game.phase == Stage::Wager && data == OfferClear && !game.reserved) game.remoteOffer.reset();
            break;
        case Kind::Fund:
            if (game.phase == Stage::Wager && game.remoteOffer && data == *game.remoteOffer &&
                game.localOffer && data == *game.localOffer) {
                game.otherReserved = true;
                TryWager();
            }
            break;
        case Kind::CourseX:
        case Kind::CourseY:
        case Kind::CourseZ:
            if (game.phase == Stage::WaitCourse && SetupSide() != game.localSide) {
                const auto axis = static_cast<unsigned>(kind) - static_cast<unsigned>(Kind::CourseX);
                const auto anchor = Axis(game.anchor, axis);
                Axis(game.tee, axis) = anchor + Decode(data, 14, 2);
                Axis(game.cup, axis) = anchor + Decode(data >> 14, 14, 2);
                game.terrainBits |= 1u << axis;
                if (game.terrainBits == 7) StartCourse();
            }
            break;
        case Kind::Ready:
            if ((data & 0x7f) != game.revision) break;
            if ((data & ShotPitchFlag) == ShotPitchFlag) {
                if (game.side != game.localSide && !game.commitSeen) game.remoteShotPitch = (data >> 8) & 255u;
            } else if (data & ConcedeHoleFlag) {
                if (game.side != game.localSide && (game.phase == Stage::Aim || game.phase == Stage::Arrive) &&
                    !game.commitSeen && game.remoteSwingAt == Clock::time_point{}) ConcedeHole();
            } else if (data & SwingPreviewFlag) {
                if (game.side != game.localSide && game.phase == Stage::Aim && !game.commitSeen &&
                    game.remoteSwingAt == Clock::time_point{}) {
                    game.remoteSwingAt = Clock::now();
                    game.strength = float((data >> 7) & 255) / 255.f;
                    game.putt = (data & (1u << 15)) != 0;
                    game.yaw = float((data >> 16) & 127) * Tau / 128.f;
                    game.remoteContinuous = (data & ContinuousStrokeFlag) != 0;
                    game.strokeAngle = game.clubAngle;
                    game.strokeSpeed = ChargeAngle(game.putt, data & StrokeRisingFlag ? .78f : -.78f);
                    SKSE::log::debug("[golf-pose] remote swing received revision={}", game.revision);
                }
            } else if (data & AimPoseFlag) {
                if (game.side != game.localSide && game.phase == Stage::Aim && game.remoteSwingAt == Clock::time_point{}) {
                    game.yaw = float((data >> 15) & 127) * Tau / 128.f;
                    game.strength = float((data >> 7) & 127) / 127.f;
                    game.putt = (data & (1u << 14)) != 0;
                }
            } else if (data & FilmReady) game.peerReady = true;
            else if (data & ChooseSkip) game.otherSkip = true;
            else if (game.phase == Stage::Arrive) game.peerReady = true;
            break;
        case Kind::Shot:
            if ((data >> 21) != game.revision || game.side == game.localSide ||
                (game.phase != Stage::Aim && game.phase != Stage::Arrive) || game.commitSeen) break;
            game.commitSeen = true;
            game.viewOrbit = 0;
            if (game.remoteSwingAt == Clock::time_point{}) {
                const auto power = float((data >> 12) & 255) / 255.f;
                game.strokeAngle = ChargeAngle((data & (1u << 20)) != 0, power);
                game.strokeSpeed = 0;
                game.strength = power;
            }
            StartFlight((data & 0x1fffff) | (game.remoteShotPitch << 21));
            break;
        case Kind::ResultPosition:
            if (!Host() && game.phase == Stage::Flight) game.remoteResultXY = data;
            break;
        case Kind::Result:
            if (!Host() && game.phase == Stage::Flight && (data >> 17) == game.revision) {
                const auto outcome = static_cast<Outcome>((data >> 14) & 7);
                if (outcome < Outcome::Rest || outcome > Outcome::Invalid) break;
                const Point landing = game.tee + Point{Decode(game.remoteResultXY, 14, 2),
                    Decode(game.remoteResultXY >> 14, 14, 2), Decode(data, 14, 2)};
                if (landing.GetDistance(game.tee) < Area + 3) CompleteShot(outcome, landing);
            }
            break;
        default: break;
        }
    }

    void Wager()
    {
        Acquire();
        auto* controls = RE::ControlMap::GetSingleton();
        if (controls->GetRuntimeData().enabledControls.all(Flag::kLooking)) {
            controls->ToggleControls(Flag::kLooking, false, false);
            game.lookBlocked = true;
        }
        wagerDraft = 0;
        link.token = joinCode;
        for (auto& model : game.models) Show(model, false);
        ClearProps(game.lobbyProps);
        ClearProps(game.worldProps);
        game.deadline = Clock::now() + 120s;
        link.seen = Clock::now();
        Change(Stage::Wager);
        game.playerNames[game.localSide] = CharacterName(Player());
        game.playerNames[game.localSide ^ 1] = CharacterName(RE::TESForm::LookupByID<RE::Actor>(link.peer));
        SendPlayerName();
    }

    void Discover(Kind kind, const SkyBridge::ReceivedPacket& packet)
    {
        if (kind == Kind::Join) {
            if (game.phase == Stage::Lobby && game.host && packet.session == link.session && packet.data > JoinRequestVersion && packet.data <= (JoinRequestVersion | JoinTokenMask)) {
                auto* peer = RE::TESForm::LookupByID<RE::Actor>(packet.actor);
                if (!peer || peer->GetWorldspace() != Player()->GetWorldspace() || peer->GetPosition().GetDistance(game.anchor) > 410) return;
                joinCode = static_cast<unsigned>(packet.data) & JoinTokenMask;
                if (!link.Raw(Kind::Join, AcceptJoin())) return;
                link.peer = packet.actor;
                game.localSide = 0;
                Wager();
            } else if (game.phase == Stage::Joining && packet.actor == link.peer && packet.session == link.session) {
                const auto rounds = AcceptedRounds(packet.data,joinCode);
                if (!rounds) return;
                game.holeLimit = rounds;
                Wager();
            } else if (game.host && game.phase == Stage::Wager && packet.actor == link.peer &&
                packet.session == link.session && packet.data == (JoinRequestVersion | joinCode)) {
                link.Raw(Kind::Join, AcceptJoin());
            }
            return;
        }
        if (game.phase != Stage::Idle || packet.data >= (1u << 25)) return;
        auto* peer = RE::TESForm::LookupByID<RE::Actor>(packet.actor);
        if (!peer || !peer->GetWorldspace() || peer->GetWorldspace() != Player()->GetWorldspace()) return;
        const auto find = [&](const Invitation& inv) { return inv.id == packet.session && inv.actor == packet.actor; };
        auto item = std::ranges::find_if(invitations, find);
        if (item == invitations.end()) {
            if (invitations.size() >= 12) return;
            invitations.push_back({packet.session, packet.actor});
            item = std::prev(invitations.end());
        }
        const auto axis = static_cast<unsigned>(kind) - 1;
        Axis(item->point, axis) = Decode(static_cast<unsigned>(packet.data), 25, 4);
        item->axes |= 1u << axis;
        item->seen = Clock::now();
        if (item->axes == 7 && item->point.GetDistance(Player()->GetPosition()) <= 3900) {
            link.api->setSessionPosition(link.channel, item->id, item->actor, item->point.x, item->point.y, item->point.z);
        }
    }

    void ClearInvitations()
    {
        for (auto& entry : invitations)
            ClearProps(entry.models);
        invitations.clear();
    }

    Invitation* AimedInvitation()
    {
        Point eye{}, ray{};
        if (!AimRay(eye, ray)) return nullptr;
        Invitation* best{};
        auto closest = 36.f;
        for (auto& inv : invitations) {
            if (inv.axes != 7 || Player()->GetPosition().GetDistance(inv.point) > 300) continue;
            const auto delta = inv.point + Point{0, 0, 12} - eye;
            const auto along = delta.Dot(ray);
            const auto miss = (delta - ray * along).Length();
            if (along > 0 && miss < closest) { closest = miss; best = &inv; }
        }
        return best;
    }

    void Join()
    {
        const auto* match = AimedInvitation();
        if (!match || !link.Connect()) return;
        Reset(false, false);
        game.mode = Mode::Online;
        game.host = false;
        game.anchor = match->point;
        game.localSide = 1;
        game.playerWorld = World();
        link.session = match->id;
        link.peer = match->actor;
        link.api->setSessionPosition(link.channel, link.session, link.peer, game.anchor.x, game.anchor.y, game.anchor.z);
        joinCode = std::uniform_int_distribution<unsigned>(1, JoinTokenMask)(randomEngine);
        ClearInvitations();
        game.deadline = Clock::now() + 18s;
        Change(Stage::Joining);
    }

    void Start(Mode mode)
    {
        if (game.phase != Stage::Idle && game.phase != Stage::Finished) {
            Notice("Finish or leave the current match first.");
            return;
        }
        if (game.phase == Stage::Finished && (!game.refunded || (Online() && link.peer && Clock::now() - game.since < 3s))) return;
        Reset(false);
        auto* p = Player();
        if (!p || !p->Is3DLoaded() || !p->GetParentCell() || (mode == Mode::Online && !p->GetWorldspace())) {
            Notice("Load a location first. Online golf requires an outdoor location.");
            return;
        }
        if (!RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESObjectSTAT>(0x800, "SkyGolfAssets.esp")) {
            Notice("Enable SkyGolfAssets.esp before starting.");
            return;
        }
        game.mode = mode;
        game.holeLimit = unsigned(configuredRounds.load());
        game.playerWorld = World();
        game.anchor = p->GetPosition();
        ClearInvitations();
        if (mode == Mode::CallSomeone) {
            RE::Actor* candidate{};
            float nearest = 2000.f;
            RE::TES::GetSingleton()->ForEachReferenceInRange(p, nearest, [&](RE::TESObjectREFR* ref) {
                auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
                if (actor && actor != p && !actor->IsDead() && !actor->IsDisabled() && !actor->IsChild() &&
                    actor->Is3DLoaded() && !actor->IsDynamicForm() && !actor->IsInCombat() &&
                    !actor->IsHostileToActor(p) && actor->HasKeywordString("ActorTypeNPC")) {
                    const auto distance = actor->GetPosition().GetDistance(game.anchor);
                    if (distance < nearest) { candidate = actor; nearest = distance; }
                }
                return RE::BSContainer::ForEachResult::kContinue;
            });
            if (!candidate) { Notice("No available NPC nearby."); return; }
            game.opponent = candidate->GetHandle();
            const auto* name = candidate->GetDisplayFullName();
            game.opponentName = name && *name ? name : "nearby NPC";
            const auto point = Stand(game.anchor, Horizontal(p->GetAngleZ()), 85.f);
            if (!point || !SendOpponentTo(*point)) {
                DismissOpponent();
                Notice("Could not call an NPC here.");
                return;
            }
            Change(Stage::Calling);
            game.deadline = Clock::now() + 35s;
            return;
        }
        if (mode != Mode::Online) {
            StartMatch();
            return;
        }
        link.Connect();
        if (!link.api || !link.api->requestEnableForSend() || !link.Connect()) {
            Notice("Connect PlayerHub and enable SkyBridge first.");
            return;
        }
        const auto position = Ground(p->GetPosition() + Horizontal(p->GetAngleZ()) * 75);
        if (!position) { Notice("No safe ground for the lobby tee."); return; }
        game.anchor = {Decode(Encode(position->x, 25, 4), 25, 4), Decode(Encode(position->y, 25, 4), 25, 4),
            Decode(Encode(position->z, 25, 4), 25, 4)};
        link.session = std::uniform_int_distribution<unsigned>(1, 65535)(randomEngine);
        link.api->setSessionPosition(link.channel, link.session, 0, game.anchor.x, game.anchor.y, game.anchor.z);
        LobbyModels(game.lobbyProps, game.anchor);
        Change(Stage::Lobby);
    }

    void MainAction()
    {
        if (game.phase == Stage::Idle) { Join(); return; }
        if (game.paused) return;
        if ((game.phase == Stage::Tee || game.phase == Stage::Cup) && game.teePickValid) {
            if (game.phase == Stage::Tee) {
                game.tee = game.groundedCandidate;
                Model(game.models[TeePin], TeePin, game.tee);
                Change(Stage::Cup);
                game.teePickValid = game.placementHit = false;
            } else {
                game.cup = game.groundedCandidate;
                SubmitCourse();
            }
        } else if (game.phase == Stage::Cinema && !game.skip) {
            game.skip = true;
            if (Online()) link.Queue(Kind::Ready, ChooseSkip | game.revision);
        }
    }

    float HeldPower(bool* rising = nullptr)
    {
        const auto wave = std::fmod(std::max(0.f,std::chrono::duration<float>(Clock::now() - game.since).count()) * .78f, 2.f);
        if (rising) *rising = wave < 1.f;
        return std::max(.01f, 1.f - std::abs(wave - 1.f));
    }

    bool CanStrike()
    {
        return game.phase == Stage::Aim && !game.paused && (!Online() || game.side == game.localSide) &&
            !ComputerTurn();
    }

    void ShowClub(Point ball, float angle)
    {
        const auto forward = Horizontal(game.clubYaw);
        const Point across{forward.y, -forward.x, 0};
        const auto grip = ball + across * 15.f + forward * (std::sin(angle) * 19.f) +
            Point{0, 0, std::sqrt(ClubReach * ClubReach - 15.f * 15.f) + (1.f - std::cos(angle)) * 22.f};
        const auto shaft = Unit(Unit(ball - grip) * std::cos(angle) + forward * std::sin(angle));
        const auto right = Unit(across - shaft * across.Dot(shaft));
        game.clubVisual = {grip, shaft, right, game.putt};
    }

    void AimClub(float charge, float dt)
    {
        const auto blend = 1.f - std::exp(-26.f * dt);
        game.clubYaw += std::remainder(game.yaw - game.clubYaw, Tau) * blend;
        const auto next = std::lerp(game.clubAngle, ChargeAngle(game.putt, charge), blend);
        if (dt > .001f) game.clubSpeed = (next - game.clubAngle) / dt;
        game.clubAngle = next;
    }

    float RemoteClubAngle(float elapsed)
    {
        return game.remoteContinuous ?
            ContinuousSwing(elapsed, game.strokeAngle, game.strokeSpeed, game.putt, game.strength) :
            SwingAngle(std::min(elapsed, .72f), game.putt, game.strength);
    }

    void Tick()
    {
        const auto now = Clock::now();
        const auto dt = std::clamp(std::chrono::duration<float>(now - game.ticked).count(), 0.f, .05f);
        game.ticked = now;
        auto* p = Player();
        if (!p || !p->Is3DLoaded() || !p->GetParentCell()) { Publish(); return; }
        if (loadedRefund && Gold()) {
            const auto amount = loadedRefund.exchange(0u);
            if (amount) p->AddObjectToContainer(Gold(), nullptr, static_cast<int>(amount), nullptr);
        }
        if (!loadedProps.empty()) {
            for (const auto id : std::exchange(loadedProps, {})) {
                Ref ref{RE::TESForm::LookupByID<RE::TESObjectREFR>(id)};
                if (!ref || !ref->IsDynamicForm()) continue;
                const auto* base = ref->GetBaseObject();
                for (unsigned i = 0; base && i < MeshCount; ++i) {
                    if (base == RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESObjectSTAT>(0x800 + i, "SkyGolfAssets.esp")) {
                        Remove(ref);
                        break;
                    }
                }
            }
        }
        if (game.phase != Stage::Idle && game.playerWorld != World()) {
            Reset(false);
            Notice("Match ended after changing worldspaces.");
        }
        link.Connect();
        if (link.api && link.channel && ((Online() && game.phase != Stage::Idle) || !invitations.empty()))
            link.api->markActivity(link.channel);
        link.Tick(Discover, Handle);
        if (game.phase == Stage::Idle) {
            std::erase_if(invitations, [&](Invitation& inv) {
                auto* actor = RE::TESForm::LookupByID<RE::Actor>(inv.actor);
                const bool stale = now - inv.seen > 16s || !actor || actor->GetWorldspace() != p->GetWorldspace();
                if (stale || inv.point.GetDistance(p->GetPosition()) >= 3900) ClearProps(inv.models);
                else if (inv.axes == 7 && inv.point.GetDistance(p->GetPosition()) < 3900) LobbyModels(inv.models, inv.point);
                return stale;
            });
            Publish();
            return;
        }
        if (game.npcMarker) {
            if (auto* model = game.npcMarker->Get3D()) model->SetAppCulled(true);
        }
        if (game.phase == Stage::Calling) {
            auto actor = game.opponent.get();
            if (actor && game.npcMarker && actor->GetPosition().GetDistance(game.npcMarker->GetPosition()) < 140.f) {
                game.anchor = p->GetPosition();
                StartMatch();
            } else if (!actor || actor->IsDead() || actor->IsInCombat() || now >= game.deadline) {
                Reset(false);
                Notice("The NPC could not reach you.");
            }
            Publish();
            return;
        }
        if (game.phase == Stage::Finished) {
            if (game.closing && !game.refunded && (link.pending.empty() || now >= game.deadline)) {
                const bool confirmed = link.pending.empty();
                End(confirmed ? game.closingCode & 3 : 0, (game.closingCode & FinalFlag) != 0);
            } else if (now >= game.deadline) Reset(false);
            Publish();
            return;
        }

        if (game.phase == Stage::Lobby || game.phase == Stage::Joining) {
            if (now >= game.nextAnnounce && link.api && link.api->ready(link.channel)) {
                const auto axis = game.announceAxis;
                const bool sent = game.phase == Stage::Lobby ?
                    link.Raw(static_cast<Kind>(axis + 1), Encode(Axis(game.anchor, axis), 25, 4)) : link.Raw(Kind::Join, JoinRequestVersion | joinCode);
                if (sent) { game.announceAxis = (axis + 1) % 3; game.nextAnnounce = now + 370ms; }
            }
            if (game.phase == Stage::Joining && now >= game.deadline) End(0, false);
            if (game.phase == Stage::Lobby) {
                if (p->GetPosition().GetDistance(game.anchor) > 3900) End(0, false);
                else LobbyModels(game.lobbyProps, game.anchor);
            }
            Publish();
            return;
        }

        if (Online() && link.peer) {
            const bool lost = now - link.seen > 14s;
            if (lost && !game.paused) {
                game.paused = true;
                game.pauseSince = now;
                game.remoteSwingAt = {};
                Notice("Connection lost. Match paused.");
            }
            if (!lost && game.paused) {
                game.since += now - game.pauseSince;
                game.paused = false;
                Notice("Connection restored.");
            }
            if (now - link.seen > 90s || link.failed) { End(0, false); Publish(); return; }
        }
        if (game.paused) { Publish(); return; }

        switch (game.phase) {
        case Stage::Wager:
            if (now >= game.deadline) RequestClose(0);
            break;
        case Stage::Tee:
        case Stage::Cup:
            DrawPlacement(dt);
            break;
        case Stage::Arrive: {
            SetAimView(dt);
            const auto goal = Online() && game.side != game.localSide ? game.nearStand : game.stand;
            if (!game.localReady && p->GetPosition().GetDistance(goal) < 42 && now - game.since > 400ms) {
                game.localReady = true;
                Remove(game.transitMarker);
                if (Online()) link.Queue(Kind::Ready, game.revision);
            }
            if (game.localReady && (!Online() || game.peerReady)) EnterAim();
            else if (now - game.since > 20s) RequestClose(0);
            break;
        }
        case Stage::Aim: {
            const bool cpu = ComputerTurn();
            const bool human = !Online() || game.side == game.localSide;
            if (human && !cpu) {
                if (game.armed) game.strength = HeldPower();
                if (now < game.aimStickUntil) {
                    game.yaw = std::remainder(game.yaw + game.aimStick.x * 2.5f * dt, Tau);
                    if (!game.overhead) game.aimPitch = std::clamp(game.aimPitch + game.aimStick.y * 1.5f * dt, -MaxAimPitch, MaxAimPitch);
                }
                Preview(dt);
                const auto charge = game.armed ? game.strength : 0.f;
                AimClub(charge, dt);
                if (Online() && now >= game.aimSent && link.pending.empty() && link.api && link.api->ready(link.channel)) {
                    const auto yaw = (EncodeShot(game.yaw,0,false) & 4095) >> 5;
                    const auto data = AimPoseFlag | game.revision | (unsigned(std::lround(charge*127)) << 7) |
                        (unsigned(game.putt) << 14) | (yaw << 15);
                    if (data != game.lastAimPacket && link.Raw(Kind::Ready,data)) {
                        game.lastAimPacket = data;
                        game.aimSent = now + 175ms;
                    }
                }
            } else if (!human && game.remoteSwingAt == Clock::time_point{}) {
                AimClub(game.strength, dt);
            }
            const auto previewAngle = game.remoteSwingAt == Clock::time_point{} ? game.clubAngle :
                RemoteClubAngle(std::chrono::duration<float>(now - game.remoteSwingAt).count());
            ShowClub(game.seats[game.side].ball, previewAngle);
            CourseModels();
            SetAimView(dt);
            if (cpu && now - game.since > 900ms) {
                if (const auto shot = PlanCPU()) BeginLocalSwing(*shot);
            }
            break;
        }
        case Stage::Swing: {
            const auto time = std::chrono::duration<float>(now - game.since).count();
            const auto power = float((game.chosenShot >> 12) & 255) / 255.f;
            const auto ball = game.seats[game.side].ball;
            game.clubYaw += std::remainder(game.yaw - game.clubYaw, Tau) * (1.f - std::exp(-26.f * dt));
            ShowClub(ball, ContinuousSwing(std::min(time, StrokeContact), game.strokeAngle, game.strokeSpeed, game.putt, power));
            CourseModels();
            SetAimView(dt);
            if (time >= StrokeContact) {
                game.impactTime = StrokeContact;
                CommitLocalSwing();
            }
            break;
        }
        case Stage::Flight: {
            if (now - game.since <= 440ms) {
                const auto follow = std::chrono::duration<float>(now - game.since).count();
                game.clubYaw = game.yaw;
                const auto angle = Online() && game.side != game.localSide ?
                    RemoteClubAngle((game.remoteContinuous ? StrokeContact : .55f) + follow) :
                    ContinuousSwing(game.impactTime + follow, game.strokeAngle, game.strokeSpeed, game.putt,
                        float((game.chosenShot >> 12) & 255) / 255.f);
                ShowClub(game.flightOrigin, angle);
            } else game.clubVisual.reset();
            game.flightAccumulator += dt;
            while (game.flightAccumulator >= Step && game.flight.result == Outcome::Moving) {
                AdvanceCourse(game.flight);
                game.flightAccumulator -= Step;
                game.ballTrail.push_back(game.flight.point);
                if (game.ballTrail.size() > 10) game.ballTrail.pop_front();
            }
            game.seats[game.side].ball = game.flight.point;
            CourseModels();
            const auto path = Horizontal(static_cast<float>(game.chosenShot & 4095) * Tau / 4096);
            SetFreeView(game.flight.point, game.flight.point - Horizontal(std::atan2(path.x,path.y) + game.viewOrbit) * 115.f + Point{0, 0, 66}, dt);
            if (Host() && game.flight.result != Outcome::Moving && now - game.since >= 440ms) {
                auto outcome = game.flight.result;
                auto point = game.flight.point;
                if (outcome == Outcome::Rest && !PlayableLie(point, {path.y, -path.x, 0})) outcome = Outcome::Invalid;
                if (outcome != game.flight.result && spdlog::should_log(spdlog::level::debug))
                    SKSE::log::debug("[golf-cells] landing rejected by stance validation revision={} at={} [{}]",
                        game.revision, XYZ(point), CellInfo(point));
                if (outcome == Outcome::Outside || outcome == Outcome::Invalid) point = game.flightOrigin;
                game.seats[game.side].ball = game.flightOrigin;
                if (Online()) SendResult(outcome, point);
                game.peerReady = game.localReady = false;
                CompleteShot(outcome, point);
            }
            break;
        }
        case Stage::Cinema:
            CourseModels();
            game.cameraAngle += .54f * dt;
            SetFreeView(game.flight.point, game.flight.point + Horizontal(game.cameraAngle - 2.1f + game.viewOrbit) * 125.0f + Point{0,0,65}, dt);
            if (!game.localReady && (now - game.since >= 5s || (game.skip && (!Online() || game.otherSkip)))) {
                game.localReady = true;
                if (Online()) link.Queue(Kind::Ready, FilmReady | game.revision);
            }
            if (game.localReady && (!Online() || game.peerReady)) NextTurn();
            break;
        default: break;
        }
        Publish();
    }
}
