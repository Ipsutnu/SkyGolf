#include "PCH.h"
#include "Physics.h"
#include "Stroke.h"
#include "Link.h"
#include <spdlog/sinks/basic_file_sink.h>

namespace golf
{
    using Ref = RE::NiPointer<RE::TESObjectREFR>;
    using Flag = RE::ControlMap::UEFlag;
    constexpr auto Ini = L"Data/SKSE/Plugins/SkyGolf.ini";
    constexpr unsigned CloseFlag = 1u << 27;
    constexpr unsigned AimPoseFlag = 1u << 22;
    constexpr unsigned SwingPreviewFlag = 1u << 23;
    constexpr unsigned StrokeRisingFlag = 1u << 24;
    constexpr unsigned ContinuousStrokeFlag = 1u << 25;
    constexpr unsigned ConcedeHoleFlag = 1u << 26;
    constexpr unsigned ShotPitchFlag = ConcedeHoleFlag | (1u << 7);
    constexpr unsigned FinalFlag = 1u << 26;
    constexpr float Tau = 2 * std::numbers::pi_v<float>, BridgeRadius = 4096;
    constexpr unsigned Limit = 8, SoloLimit = 10;
    enum class Mode { Local, CallSomeone, CPU, Online };
    enum class Stage { Idle, Calling, Lobby, Joining, Wager, WaitCourse, Tee, Cup, Arrive, Aim, Swing, Flight, Cinema, Finished };
    enum Mesh : unsigned { WhiteBall, BlueBall, TeePin, Iron, Putter, Flagpole, Beacon, Valid, Invalid,
        IronWood, PutterWood, IronBlack, PutterBlack, FlagGlow, FlagBlue, FlagRed,
        BallGlow, BallBlueGlow, BallRedGlow, MeshCount };
    std::array<std::atomic_uint, 3> styles{1u, 1u, 1u};
    constexpr std::array styleKeys{L"Club", L"Flag", L"Ball"};
    Mesh BallMesh(unsigned seat) { return styles[2] == 0 ? WhiteBall : styles[2] == 1 ? BallGlow : seat ? BallRedGlow : BallBlueGlow; }
    Mesh FlagMesh(unsigned seat) { return styles[1] == 0 ? Flagpole : styles[1] == 1 ? FlagGlow : seat ? FlagRed : FlagBlue; }
    Mesh ClubMesh(bool putter)
    {
        const auto style = styles[0].load();
        return static_cast<Mesh>((style == 0 ? IronWood : style == 2 ? IronBlack : Iron) + unsigned(putter));
    }
    bool DiagnosticSample(Clock::time_point& next, std::chrono::milliseconds interval = 500ms)
    {
        const auto now = Clock::now();
        if (!spdlog::should_log(spdlog::level::debug) || now < next) return false;
        next = now + interval;
        return true;
    }

    auto XYZ(const Point& point) { return std::format("({:.2f},{:.2f},{:.2f})", point.x, point.y, point.z); }

    constexpr float BallVisualLift = 2.3f;

    void Remove(Ref& ref);
    void Show(const Ref& ref, bool visible);
    void Model(Ref& ref, Mesh mesh, Point p, Point rotation = {});

    RE::PlayerCharacter* Player();

    RE::TESObjectCELL* CellAt(Point position)
    {
        auto* player = Player();
        auto* cell = player ? player->GetParentCell() : nullptr;
        return cell && cell->IsInteriorCell() ? cell : RE::TES::GetSingleton()->GetCell(position);
    }

    struct SceneProp
    {
        RE::NiPointer<RE::NiNode> node;
        Mesh mesh{MeshCount};
        Clock::time_point retry{};

        void Clear()
        {
            if (node && node->parent) node->parent->DetachChild(node.get());
            node.reset();
            mesh = MeshCount;
            retry = {};
        }

        void Draw(Mesh wanted, Point position, const RE::NiMatrix3& rotation = {}, float scale = 1.f,
            RE::NiNode* attachment = nullptr)
        {
            static constexpr std::array paths{"Ball.nif", "BallBlue.nif", "Tee.nif", "Iron.nif", "Putter.nif",
                "Hole.nif", "Beacon.nif", "Valid.nif", "Invalid.nif", "IronWood.nif", "PutterWood.nif",
                "IronBlack.nif", "PutterBlack.nif", "HoleWhiteGlow.nif", "HoleBlue.nif", "HoleRed.nif",
                "BallWhiteGlow.nif", "BallBlueGlow.nif", "BallRedGlow.nif"};
            auto* cell = CellAt(position);
            auto* loaded = cell && cell->IsAttached() ? cell->GetRuntimeData().loadedData : nullptr;
            auto* parent = attachment ? attachment : loaded ? loaded->cell3D.get() : nullptr;
            if (!parent) {
                Clear();
                return;
            }
            if (mesh != wanted || (node && node->parent != parent)) {
                Clear();
                mesh = wanted;
            }
            if (!node) {
                if (Clock::now() < retry) return;
                retry = Clock::now() + 1s;
                const auto path = std::string("SkyGolf\\") + paths[wanted];
                RE::NiPointer<RE::NiNode> source;
                const auto status = RE::BSModelDB::Demand(path.c_str(), source, {});
                if (!source) {
                    SKSE::log::debug("[golf-3d] model={} load={}",path, unsigned(status));
                    return;
                }
                RE::NiPointer<RE::NiNode> model{RE::NiNode::Create()};
                if (!model) return;
                unsigned count{};
                for (const auto& child : source->GetChildren()) {
                    if (!child) continue;
                    RE::NiPointer<RE::NiObject> copy{child->Clone()};
                    auto* visual = copy ? netimmerse_cast<RE::NiAVObject*>(copy.get()) : nullptr;
                    if (!visual || visual == child.get()) continue;
                    visual->SetAppCulled(false);
                    model->AttachChild(visual, true);
                    ++count;
                }
                if (!count) return;
                parent->AttachChild(model.get(), true);
                node = std::move(model);
                SKSE::log::debug("[golf-3d] model={} children={} cell={:08X} hand={} attached={}",path,count,
                    cell ? cell->GetFormID() : 0,attachment != nullptr,node->parent == parent);
            }
            node->SetAppCulled(false);
            node->local.translate = parent->world.Invert() * position;
            node->local.rotate = parent->world.rotate.Transpose() * rotation;
            node->local.scale = scale / std::max(.001f,parent->world.scale);
            RE::NiUpdateData update{};
            node->Update(update);
            parent->UpdateWorldBound();
        }
    };

    template<size_t Count>
    void ClearProps(std::array<SceneProp, Count>& props)
    {
        for (auto& prop : props) prop.Clear();
    }

    constexpr float ClubScale = 1.4f;
    constexpr float ClubReach = (42.5f - 4.f) * ClubScale;
    std::atomic_int configuredRounds{int(DefaultHoles)};

    struct Seat
    {
        Point ball{};
        RE::NiMatrix3 ballRotation{};
        unsigned count{}, points{}, soloShots{};
        bool finished{}, conceded{}, holed{};
        std::vector<unsigned> rejectedShots;
        std::array<unsigned, MaxHoles> scores{};
    };

    struct ClubVisual
    {
        Point grip, direction, right;
        bool putter;
    };

    struct Match
    {
        Mode mode{};
        Stage phase{};
        bool host{true}, invited{}, reserved{}, otherReserved{}, localReady{}, peerReady{}, paused{};
        bool refunded{}, closing{}, resultSeen{}, commitSeen{}, skip{}, otherSkip{}, lookBlocked{};
        bool placementHit{}, teePickValid{}, showBeacon{}, cameraOwned{}, savedGod{}, putt{}, armed{};
        unsigned holeLimit{DefaultHoles};
        unsigned hole{}, starter{}, side{}, localSide{}, revision{1}, chosenShot{}, terrainBits{};
        unsigned escrow{}, stake{}, closingCode{}, playerWorld{}, previewShot{}, previewSteps{}, cpuAttempt{}, cpuBest{};
        Clock::time_point remoteSwingAt{};
        float placementBoost{2.4f};
        float aimZoom{92.f}, aimPitch{}, viewOrbit{}, clubYaw{}, clubAngle{}, clubSpeed{};
        float strokeAngle{}, strokeSpeed{}, impactTime{};
        bool remoteContinuous{}, replayShot{};
        Clock::time_point aimSent{}, aimStickUntil{};
        Point aimStick{};
        bool overhead{};
        unsigned remoteShotPitch{};
        std::optional<float> placementFov;
        std::optional<RE::NiFrustum> placementFrustum;
        unsigned lastAimPacket{};
        std::optional<unsigned> localOffer, remoteOffer;
        unsigned remoteResultXY{};
        Flag disabled{};
        RE::BSTSmartPointer<RE::TESCameraState> savedCamera;
        Point entry{}, entryAngle{}, anchor{}, tee{}, cup{}, candidate{}, groundedCandidate{}, stand{}, nearStand{}, flightOrigin{};
        float yaw{}, strength{}, flightAccumulator{}, cameraAngle{}, cpuBestCost{};
        std::array<Seat, 2> seats{};
        std::array<Ref, MeshCount> models{};
        Ref transitMarker, npcMarker;
        RE::ActorHandle opponent;
        std::string opponentName, incomingName;
        std::array<std::string, 2> playerNames;
        std::vector<unsigned> cpuTrials;
        std::array<SceneProp,4> lobbyProps;
        std::array<SceneProp,4> worldProps;
        std::optional<Point> followTarget;
        BallFlight flight{}, previewFlight{};
        std::optional<ClubVisual> clubVisual;
        std::vector<PathSample> trajectory, previewSamples, previewTarget;
        std::deque<Point> ballTrail;
        Clock::time_point deadline{}, since{}, ticked{}, previewAt{}, nextAnnounce{}, pauseSince{};
        unsigned announceAxis{};
    } game;

    struct Invitation
    {
        unsigned id{}, actor{}, axes{};
        Point point{};
        Clock::time_point seen{};
        std::array<SceneProp, 4> models{};
    };
    std::vector<Invitation> invitations;
    Link link;
    std::mt19937 randomEngine{std::random_device{}()};
    std::atomic_bool debugEnabled{}, queued{};
    std::string notification;
    Clock::time_point notificationUntil{};
    void Publish();
    void Change(Stage stage) { game.phase = stage; game.since = Clock::now(); }
    RE::PlayerCharacter* Player() { return RE::PlayerCharacter::GetSingleton(); }
    bool Online() { return game.mode == Mode::Online; }
    bool Host() { return !Online() || game.host; }
    bool ComputerOpponent() { return game.mode == Mode::CPU || game.mode == Mode::CallSomeone; }

    bool ComputerTurn() { return ComputerOpponent() && game.side == 1 && game.seats[1].rejectedShots.size() < 3; }

    unsigned World()
    {
        const auto* player = Player();
        const auto* world = player ? player->GetWorldspace() : nullptr;
        const auto* cell = player ? player->GetParentCell() : nullptr;
        return world ? world->GetFormID() : cell ? cell->GetFormID() : 0;
    }
    unsigned SetupSide() { return (game.starter + game.hole) & 1; }

    void Notice(std::string text)
    {
        SKSE::log::debug("{}", text);
        notification = std::move(text);
        notificationUntil = Clock::now() + 4500ms;
    }

    Point Unit(Point p)
    {
        const auto length = p.Length();
        return length > 0.0001f ? p / length : Point{};
    }

    unsigned Encode(float value, unsigned bits, float scale)
    {
        return static_cast<unsigned>(std::lround(value * scale)) & ((1u << bits) - 1);
    }

    float Decode(unsigned value, unsigned bits, float scale)
    {
        const auto sign = 1u << (bits - 1);
        value &= (2 * sign - 1);
        return static_cast<float>(static_cast<int>(value ^ sign) - static_cast<int>(sign)) / scale;
    }

    float& Axis(Point& p, unsigned axis) { return axis == 0 ? p.x : axis == 1 ? p.y : p.z; }

    std::optional<Hit> Cast(Point from, Point to)
    {
        auto* p = Player();
        auto* cell = p ? p->GetParentCell() : nullptr;
        auto* world = cell ? cell->GetbhkWorld() : nullptr;
        if (!world || (to - from).Length() < 0.01f) return {};
        const auto scale = RE::bhkWorld::GetWorldScale();
        const auto direction = Unit(to - from);
        const auto initial = from;
        const auto length = (to - initial).Length();
        RE::CFilter filter{};
        p->GetCollisionFilterInfo(filter);
        const RE::BSReadLockGuard lock{world->worldLock};
        for (int i = 0; i < 5 && (to - from).Dot(direction) > 0; ++i) {
            RE::bhkPickData pick{};
            pick.rayInput.from = RE::hkVector4(from * scale);
            pick.rayInput.to = RE::hkVector4(to * scale);
            pick.rayInput.filterInfo.filter = (filter.filter & 0xffff0000) | static_cast<unsigned>(RE::COL_LAYER::kProjectile);
            world->PickObject(pick);
            if (!pick.rayOutput.HasHit() || !pick.rayOutput.rootCollidable) return {};
            const auto contact = from + (to - from) * pick.rayOutput.hitFraction;
            const auto layer = pick.rayOutput.rootCollidable->GetCollisionLayer();
            if (layer == RE::COL_LAYER::kStatic || layer == RE::COL_LAYER::kGround ||
                layer == RE::COL_LAYER::kTerrain || layer == RE::COL_LAYER::kAnimStatic ||
                layer == RE::COL_LAYER::kClutter || layer == RE::COL_LAYER::kTrees) {
                alignas(16) float xyz[4];
                std::memcpy(xyz, &pick.rayOutput.normal, sizeof(xyz));
                return Hit{std::clamp((contact - initial).Dot(direction) / length, 0.0f, 1.0f), Unit({xyz[0], xyz[1], xyz[2]})};
            }
            from = contact + direction * 2.0f;
        }
        return {};
    }

    std::optional<Point> Ground(Point base, float up = 35, float down = 65)
    {
        const auto from = base + Point{0, 0, up};
        const auto to = base - Point{0, 0, down};
        const auto hit = Cast(from, to);
        if (hit && hit->normal.z >= 0.68f) {
            const auto point = from + (to - from) * hit->fraction;
            auto* cell = CellAt(point);
            float water{};
            if (cell && cell->IsAttached() && (!cell->GetWaterHeight(point, water) || water < point.z + .35f)) return point;
        }
        return {};
    }

    bool SafeStand(Point p)
    {
        return !Cast(p + Point{0, 0, 4}, p + Point{0, 0, 108}) &&
            !Cast(p + Point{-20, 0, 38}, p + Point{20, 0, 38}) &&
            !Cast(p + Point{0, -20, 38}, p + Point{0, 20, 38});
    }

    std::optional<Point> Stand(Point ball, Point preferred, float radius, std::optional<Point> occupied = {}, bool stayInRange = false)
    {
        const auto base = std::atan2(preferred.x, preferred.y);
        for (unsigned i = 0; i < 8; ++i) {
            const auto dir = Horizontal(base + static_cast<float>(i) * Tau / 8);
            const auto point = Ground(ball + dir * radius, 20, 32);
            if (point && (!stayInRange || !Online() || point->GetDistance(game.anchor) < BridgeRadius) &&
                (!occupied || std::hypot(point->x - occupied->x, point->y - occupied->y) >= 55.f) &&
                SafeStand(*point)) return point;
        }
        return {};
    }

    void Remove(Ref& ref)
    {
        if (!ref) return;
        ref->Disable();
        ref->SetDelete(true);
        ref.reset();
    }

    void Show(const Ref& ref, bool visible)
    {
        if (ref && visible == ref->IsDisabled()) {
            if (visible) ref->Enable(false);
            else ref->Disable();
        }
    }

    bool RelocatePlayer(Point position, Point angle);

    Ref Spawn(Mesh mesh, Point p)
    {
        auto* player = Player();
        auto* handler = RE::TESDataHandler::GetSingleton();
        auto* staticForm = handler->LookupForm<RE::TESObjectSTAT>(0x800 + mesh, "SkyGolfAssets.esp");
        if (!player || !player->GetParentCell() || !staticForm) return {};
        auto* cell = CellAt(p);
        if (!cell || !cell->IsAttached()) return {};
        return handler->CreateReferenceAtLocation(staticForm, p, {}, cell, player->GetWorldspace(),
            nullptr, nullptr, {}, false, true).get();
    }

    void Model(Ref& ref, Mesh mesh, Point p, Point rotation)
    {
        if (ref) {
            const auto* base = ref->GetBaseObject();
            if (!base || (base->GetFormID() & 0xffffff) != 0x800 + mesh) Remove(ref);
        }
        if (!ref) ref = Spawn(mesh, p);
        if (!ref) return;
        Show(ref, true);
        if (ref->GetPosition().GetDistance(p) > .04f) ref->SetPosition(p);
        const auto current = ref->GetAngle();
        if (current.GetDistance(rotation) > .005f) ref->SetAngle(rotation);
    }

    bool RelocatePlayer(Point position, Point angle)
    {
        auto* player = Player();
        auto* cell = CellAt(position);
        if (!player || !cell || !cell->IsAttached()) return false;
        if (cell == player->GetParentCell()) {
            player->SetPosition(position, true);
        } else {
            Remove(game.transitMarker);
            game.transitMarker = Spawn(Valid, position);
            if (!game.transitMarker) return false;
            if (auto* model = game.transitMarker->Get3D()) model->SetAppCulled(true);
            player->MoveTo(game.transitMarker.get());
        }
        player->SetAngle(angle);
        return true;
    }

    bool FreeCamera(bool enabled)
    {
        auto* camera = RE::PlayerCamera::GetSingleton();
        if (!camera) return false;
        if (enabled && !camera->IsInFreeCameraMode()) {
            camera->ForceThirdPerson();
            camera->ToggleFreeCameraMode(false);
        } else if (!enabled && camera->IsInFreeCameraMode()) {
            camera->ToggleFreeCameraMode(false);
            camera->ForceThirdPerson();
        }
        return camera->IsInFreeCameraMode() == enabled;
    }

    void Acquire()
    {
        if (game.cameraOwned) return;
        auto* p = Player();
        auto* camera = RE::PlayerCamera::GetSingleton();
        auto* controls = RE::ControlMap::GetSingleton();
        game.entry = p->GetPosition();
        game.entryAngle = p->GetAngle();
        game.savedGod = RE::PlayerCharacter::IsGodMode();
        game.savedCamera = camera->currentState;
        game.cameraOwned = true;
        constexpr auto mask = std::to_underlying(Flag::kMovement) | std::to_underlying(Flag::kFighting) |
            std::to_underlying(Flag::kActivate) | std::to_underlying(Flag::kSneaking) |
            std::to_underlying(Flag::kJumping) | std::to_underlying(Flag::kPOVSwitch);
        const auto enabled = static_cast<unsigned>(controls->GetRuntimeData().enabledControls.underlying());
        game.disabled = static_cast<Flag>(enabled & static_cast<unsigned>(mask));
        controls->ToggleControls(game.disabled, false, false);
        p->SetGodMode(true);
    }

    RE::TESPackage* OpponentPackage()
    {
        return RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESPackage>(0x840, "SkyGolfAssets.esp");
    }

    RE::PackageLocation* OpponentLocation(RE::TESPackage* package)
    {
        auto* custom = package ? skyrim_cast<RE::TESCustomPackageData*>(package->data) : nullptr;
        if (!custom || !custom->data.data) return nullptr;
        for (unsigned i = 0; i < custom->data.dataSize; ++i) {
            auto* entry = custom->data.data[i];
            if (auto* location = entry ? skyrim_cast<RE::BGSPackageDataLocation*>(entry) : nullptr)
                return location->pointer;
        }
        return nullptr;
    }

    bool SendOpponentTo(Point point)
    {
        auto actor = game.opponent.get();
        auto* package = OpponentPackage();
        auto* location = OpponentLocation(package);
        if (!actor || !location) return false;
        auto target = Spawn(Valid, point);
        if (!target) return false;
        if (auto* model = target->Get3D()) model->SetAppCulled(true);
        location->locType = RE::PackageLocation::Type::kNearReference;
        location->data.refHandle = target->GetHandle();
        location->rad = 72;
        Remove(game.npcMarker);
        game.npcMarker = std::move(target);
        if (actor->GetCurrentPackage() != package) actor->PutCreatedPackage(package, true, false, true);
        actor->EvaluatePackage(true, false);
        return true;
    }

    void DismissOpponent()
    {
        if (auto actor = game.opponent.get()) {
            if (auto* location = OpponentLocation(OpponentPackage())) {
                location->locType = RE::PackageLocation::Type::kNearSelf;
                location->data.refHandle = {};
            }
            actor->EvaluatePackage(true, false);
        }
        game.opponent = {};
        Remove(game.npcMarker);
    }

    void Release(bool moveBack)
    {
        DismissOpponent();
        if (!game.cameraOwned) return;
        game.cameraOwned = false;
        game.armed = false;
        if (auto* p = Player()) {
            if (moveBack && World() == game.playerWorld) RelocatePlayer(game.entry, game.entryAngle);
            p->SetGodMode(game.savedGod);
        }
        if (auto* camera = RE::PlayerCamera::GetSingleton()) {
            if (game.placementFov) camera->GetRuntimeData2().worldFOV = *game.placementFov;
            game.placementFov.reset();
            game.placementFrustum.reset();
            const auto* free = camera->GetRuntimeData().cameraStates[RE::CameraState::kFree].get();
            if (camera->IsInFreeCameraMode() && game.savedCamera.get() != free) FreeCamera(false);
            camera->rotationInput = {};
            camera->translationInput = {};
            if (game.savedCamera && camera->currentState.get() != game.savedCamera.get())
                camera->SetState(game.savedCamera.get());
        }
        if (auto* controls = RE::ControlMap::GetSingleton()) {
            controls->ToggleControls(game.disabled, true, false);
            if (game.lookBlocked) controls->ToggleControls(Flag::kLooking, true, false);
        }
        game.lookBlocked = false;
        game.savedCamera.reset();
        Remove(game.transitMarker);
    }

    auto* Gold() { return RE::TESForm::LookupByID<RE::TESBoundObject>(15); }

    bool Reserve(unsigned amount)
    {
        auto* p = Player();
        auto* gold = Gold();
        if (amount && (!gold || p->GetItemCount(gold) < static_cast<int>(amount))) return false;
        if (amount) p->RemoveItem(gold, static_cast<int>(amount), RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
        game.escrow = amount;
        game.stake = amount;
        game.reserved = true;
        return true;
    }

    void Settle(unsigned winner)
    {
        if (game.refunded) return;
        game.refunded = true;
        auto* gold = Gold();
        const auto held = std::exchange(game.escrow, 0u);
        const auto amount = winner == 0 ? held : winner == game.localSide + 1 ? held * 2 : 0;
        if (gold && amount && Player()) Player()->AddObjectToContainer(gold, nullptr, static_cast<int>(amount), nullptr);
        SKSE::log::debug("Wager settled: winner={} side={} held={} payout={}", winner, game.localSide, held, amount);
    }

    void Reset(bool returnToStart = true, bool refund = true)
    {
        if (refund) Settle(0);
        Release(returnToStart);
        for (auto& model : game.models) Remove(model);
        ClearProps(game.lobbyProps);
        ClearProps(game.worldProps);
        game = {};
        link.Clear();
    }

    RE::NiMatrix3 ClubBasis(Point right, Point shaft)
    {
        return RE::NiMatrix3{right, shaft.Cross(right), shaft}.Transpose();
    }

    void LobbyModels(std::array<SceneProp, 4>& models, Point point)
    {
        models[0].Draw(TeePin,point);
        models[1].Draw(BallMesh(0),point + Point{0,0,5.7f});
        const auto first = Unit({.63f,.77f,0}), second = Unit({.65f,-.75f,0});
        models[2].Draw(ClubMesh(false),point + Point{-19,-22,4},ClubBasis({0,0,1},first),ClubScale);
        models[3].Draw(ClubMesh(true),point + Point{-19,12,4},ClubBasis({0,0,1},second),ClubScale);
    }

}
#include "Game.inl"
#include "Session.inl"
#include "UI.inl"
