
namespace golf
{
    struct Vec2 { float x{}, y{}; };
    struct MenuWindow { std::atomic_bool IsOpen{false}, BlockUserInput{true}; };
    struct Viewport { unsigned id; int flags; Vec2 position, size; };
    struct Hud
    {
        Stage phase{};
        std::string title, status, score, message, winner, resultTitle, placementStep;
        unsigned completedHoles{}, winnerSide{2};
        std::array<unsigned,2> points{};
        std::array<std::array<unsigned,MaxHoles>,2> holeScores{};
        std::vector<PathSample> trajectory;
        std::vector<Point> ballTrail;
        std::array<std::optional<Point>, 2> ballCenters;
        std::optional<Vec2> holeMarker, placementPoint;
        unsigned offer{}, gold{}, otherOffer{}, holes{};
        bool offered{}, otherOffered{}, reserved{}, ownTurn{}, armed{}, putt{}, placementValid{};
        float power{};
    };
    namespace menu
    {
        using Render = void (__stdcall*)();
        MenuWindow* overlay{};
        MenuWindow* (*getMain)(){};
        bool (*button)(const char*, Vec2){};
        bool (*checkbox)(const char*, bool*){};
        bool (*slider)(const char*, int*, int, int, const char*, int){};
        void (*itemWidth)(float){};
        void (*region)(Vec2*){};
        float (*cursor)(){};
        void (*moveCursor)(float){};
        void (*sameLine)(float, float){};
        void (*dummy)(Vec2){};
        void (*labelText)(const char*, const char*){};
        Viewport* (*viewport)(){};
        void* (*foreground)(){};
        void* (*windowList)(){};
        void (*itemMin)(Vec2*){};
        bool (*itemHovered)(int){};
        bool (*itemActive)(){};
        void (*rect)(void*, Vec2, Vec2, unsigned, float, int){};
        void (*line)(void*, Vec2, Vec2, unsigned, float){};
        void (*triangle)(void*, Vec2, Vec2, Vec2, unsigned){};
        void (*addImage)(void*, void*, Vec2, Vec2, Vec2, Vec2, unsigned){};
        void* (*font)(){};
        float (*fontSize)(){};
        void (*text)(void*, const void*, float, Vec2, unsigned, const char*, const char*, float, const void*){};
        void (*measure)(Vec2*, const char*, const char*, bool, float){};
        std::mutex hudLock;
        Hud hud;
        std::atomic_int wagerX{}, wagerY{};
        std::array<bool, 256> keys{};
        constexpr unsigned White = 0xfff5f4ef, Soft = 0xffc8c5b2, GoldText = 0xff80d7ff, Dark = 0xe52a2119, Green = 0xff86df83;
        struct Option { int x, y, w, h, change; const char* label; };
        constexpr std::array buttons{
            Option{-228, -21, 64, 35, -1000, "-1000"}, Option{-158, -21, 56, 35, -100, "-100"},
            Option{-96, -21, 48, 35, -10, "-10"}, Option{48, -21, 48, 35, 10, "+10"},
            Option{102, -21, 56, 35, 100, "+100"}, Option{164, -21, 64, 35, 1000, "+1000"},
            Option{-105, 78, 210, 35, 0, "OK"},
 Option{205, -120, 27, 26, 0, "X"}
        };

        void Action()
        {
            if (game.phase != Stage::Wager) { MainAction(); return; }
            for (const auto& option : buttons) {
                const int x = wagerX, y = wagerY;
                if (x < option.x || y < option.y || x > option.x + option.w || y > option.y + option.h) continue;
                if (option.label[0] == 'X') { Forfeit(); break; }
                if (game.reserved) break;
                if (option.change == 0) { ApplyOffer(wagerDraft); break; }
                wagerDraft = static_cast<unsigned>(std::clamp(static_cast<int>(wagerDraft) + option.change, 0,
                    std::min(100000, Gold() ? Player()->GetItemCount(Gold()) : 0)));
                break;
            }
        }

        std::optional<Vec2> Screen(const Point& point)
        {
            auto* camera = SceneCamera();
            float x{}, y{}, z{};
            if (camera && camera->WorldPtToScreenPt3(point, x, y, z, .001f) &&
                std::isfinite(x) && std::isfinite(y) && x >= 0 && x <= 1 && y >= 0 && y <= 1)
                return Vec2{x, 1-y};
            return {};
        }

        struct WinnerTexture
        {
            REX::W32::ComPtr<REX::W32::ID3D11ShaderResourceView> image;
            REX::W32::ID3D11Device* device{};
            std::string name;
            int fontPixels{};
            SIZE size{};

            void Update(REX::W32::ID3D11Device* renderer, const std::string& winner, int pixels)
            {
                if (device == renderer && name == winner && fontPixels == pixels) return;
                image.Reset();
                device = renderer;
                name = winner;
                fontPixels = pixels;
                const auto count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.c_str(), -1, nullptr, 0);
                if (count < 2) return;
                std::wstring wide(count, L'\0');
                if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.c_str(), -1, wide.data(), count)) return;

                struct Raster
                {
                    HDC dc{CreateCompatibleDC(nullptr)};
                    HFONT face{};
                    HBITMAP bitmap{};
                    ~Raster()
                    {
                        if (dc) DeleteDC(dc);
                        if (bitmap) DeleteObject(bitmap);
                        if (face) DeleteObject(face);
                    }
                } raster;
                if (!raster.dc) return;
                raster.face = CreateFontW(-pixels, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                    DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
                if (!raster.face) return;
                SelectObject(raster.dc, raster.face);
                SIZE extent{};
                if (!GetTextExtentPoint32W(raster.dc, wide.data(), count - 1, &extent) || extent.cx <= 0 || extent.cx > 8192) return;
                constexpr LONG padding = 6;
                size = {extent.cx + 2*padding, extent.cy + 2*padding};
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = size.cx;
                info.bmiHeader.biHeight = -size.cy;
                info.bmiHeader.biPlanes = 1;
                info.bmiHeader.biBitCount = 32;
                info.bmiHeader.biCompression = BI_RGB;
                void* bitmapPixels{};
                raster.bitmap = CreateDIBSection(raster.dc, &info, DIB_RGB_COLORS, &bitmapPixels, nullptr, 0);
                if (!raster.bitmap || !bitmapPixels) return;
                SelectObject(raster.dc, raster.bitmap);
                PatBlt(raster.dc, 0, 0, size.cx, size.cy, BLACKNESS);
                SetBkMode(raster.dc, TRANSPARENT);
                SetTextColor(raster.dc, RGB(255,255,255));
                if (!TextOutW(raster.dc, padding, padding, wide.data(), count - 1)) return;
                GdiFlush();
                auto* rgba = static_cast<std::uint32_t*>(bitmapPixels);
                for (LONG i = 0; i < size.cx * size.cy; ++i) rgba[i] = 0x00ffffffu | ((rgba[i] & 255u) << 24);

                using namespace REX::W32;
                D3D11_TEXTURE2D_DESC desc{};
                desc.width = size.cx;
                desc.height = size.cy;
                desc.mipLevels = desc.arraySize = 1;
                desc.format = REX::W32::DXGI_FORMAT_R8G8B8A8_UNORM;
                desc.sampleDesc.count = 1;
                desc.usage = D3D11_USAGE_IMMUTABLE;
                desc.bindFlags = D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA data{rgba, static_cast<UINT>(size.cx * 4), 0};
                ComPtr<ID3D11Texture2D> texture;
                if (device->CreateTexture2D(&desc, &data, texture.GetAddressOf()) >= 0)
                    device->CreateShaderResourceView(texture.Get(), nullptr, image.GetAddressOf());
            }
        };

        bool DrawWinner(void* list, const std::string& name, Vec2 center, float width, float height)
        {
            auto* device = RE::BSGraphics::Renderer::GetDevice();
            if (!addImage || !device || width <= 0.f) return false;
            static WinnerTexture winner;
            winner.Update(device, name, std::max(1, static_cast<int>(std::ceil(height * 2.f))));
            if (!winner.image.Get()) return false;
            const auto scale = std::min(width / winner.size.cx, height / winner.size.cy);
            const Vec2 half{winner.size.cx * scale * .5f, winner.size.cy * scale * .5f};
            const Vec2 begin{std::round(center.x - half.x), std::round(center.y - half.y)};
            const Vec2 end{std::round(center.x + half.x), std::round(center.y + half.y)};
            addImage(list, winner.image.Get(), begin, end, {0,0}, {1,1}, White);
            return true;
        }

        void __stdcall Draw()
        {
            const auto* view = viewport();
            auto* list = foreground();
            const auto* face = font();
            if (!view || !list || !face || view->size.x < 16 || view->size.y < 16) return;
            std::lock_guard lock(hudLock);
            const auto& state = hud;
            const float s = std::clamp(std::min(view->size.x / 850, view->size.y / 650), .5f, 2.1f);
            const auto center = Vec2{view->position.x + view->size.x / 2, view->position.y + view->size.y / 2};
            const auto point = [&](float x, float y) { return Vec2{center.x + x * s, center.y + y * s}; };
            const auto screen = [&](Vec2 p) { return Vec2{view->position.x + p.x * view->size.x, view->position.y + p.y * view->size.y}; };
            const auto label = [&](const std::string& value, float x, float y, float size, unsigned color) {
                if (value.empty()) return;
                Vec2 extent{};
                measure(&extent, value.c_str(), nullptr, false, -1);
                const auto p = point(x,y);
                const auto height = size * s;
                const auto width = extent.x * height / std::max(1.f, fontSize());
                const Vec2 pos{p.x - width / 2, p.y - height / 2};
                text(list, face, height, {pos.x + s, pos.y + s}, 0xff000000, value.c_str(), nullptr, 0, nullptr);
                text(list, face, height, pos, color, value.c_str(), nullptr, 0, nullptr);
            };
            const float top = -view->size.y / (2.0f * s) + 55;
            const float infoX = -view->size.x / (2.0f*s) + 132;
            if (state.phase == Stage::Wager) {
                rect(list, point(-246,-124), point(246,124), Dark, 8*s, 0);
                label("Golf wager", 0, -94, 24, White);
                const auto balance = state.reserved ? "Reserved gold  " + std::to_string(state.offer) :
                    "Available gold  " + std::to_string(state.gold);
                label(balance, 0, -57, 15, Soft);
                label(std::to_string(state.offer), 0, -2, 19, GoldText);
                std::string status = state.reserved ? "Gold reserved. Waiting for opponent." :
                    state.offered ? "Offer sent. Waiting for a matching offer." : "Choose gold, then confirm.";
                if (state.otherOffered) status = std::format("Opponent: {} gold", state.otherOffer);
                label(status, 0, 68, 13, Soft);
                label(std::format("{} holes", state.holes), 0, 43, 17, GoldText);
                for (const auto& option : buttons) {
                    const auto x = wagerX.load(), y = wagerY.load();
                    const bool hover = x >= option.x && y >= option.y && x <= option.x + option.w && y <= option.y + option.h;
                    rect(list, point(static_cast<float>(option.x),static_cast<float>(option.y)),
                        point(static_cast<float>(option.x + option.w),static_cast<float>(option.y + option.h)),
                        hover ? 0xff887447 : 0xff4d3f30, 4*s, 0);
                    label(option.label, option.x + option.w*.5f, option.y + option.h*.5f, 15, White);
                }
                const auto cross = point(static_cast<float>(wagerX.load()), static_cast<float>(wagerY.load()));
                line(list, {cross.x-5*s,cross.y}, {cross.x+5*s,cross.y}, White, 1.5f*s);
                line(list, {cross.x,cross.y-5*s}, {cross.x,cross.y+5*s}, White, 1.5f*s);
            } else if (!state.resultTitle.empty()) {
                const auto half = std::min(300.f, view->size.x / (2.f * s) - 8.f);
                const auto topEdge = state.winner.empty() ? -90.f : -125.f;
                const auto bottomEdge = state.status.empty() ? 86.f : 109.f;
                rect(list,point(-half,topEdge),point(half,bottomEdge),Dark,9.f*s,0);
                label(state.resultTitle,0,state.winner.empty() ? -51.f : -100.f,state.winner.empty() ? 30.f : 18.f,Soft);
                if (!state.winner.empty() &&
                    !DrawWinner(list,state.winner,point(0,-50.f),(half*2.f-46.f)*s,96.f*s)) {
                    Vec2 extent{};
                    measure(&extent,state.winner.c_str(),nullptr,false,-1.f);
                    const auto size = std::min(90.f,(half*2.f-46.f)*fontSize()/std::max(extent.x,1.f));
                    label(state.winner,0,-50.f,std::max(1.f,size),White);
                }
                line(list,point(-half+20,-4),point(half-20,-4),0xff615248,s);
                const auto left = -half + 40.f;
                const auto right = half - 42.f;
                label("Hole",left,14,15,Soft);
                label("Points",right,14,15,Soft);
                const auto columns = std::max(1u,state.completedHoles);
                const auto spacing = (right-left-66.f)/columns;
                const auto holeX = [&](unsigned h) { return left+32.f+(float(h)+.5f)*spacing; };
                for (unsigned h = 0; h < state.completedHoles; ++h)
                    label(std::to_string(h+1),holeX(h),14,14,Soft);
                for (unsigned side = 0; side < 2; ++side) {
                    const auto y = 38.f+side*25.f;
                    const auto color = state.winnerSide == side ? GoldText : White;
                    label(std::format("P{}",side+1),left,y,17,color);
                    for (unsigned h = 0; h < state.completedHoles; ++h)
                        label(std::to_string(state.holeScores[side][h]),holeX(h),y,16,color);
                    label(std::to_string(state.points[side]),right,y,20,color);
                }
                label(state.status,0,90,15,Soft);
            } else if (!state.title.empty()) {
                rect(list, point(infoX-104,top-30), point(infoX+104,top+(state.placementStep.empty() ? 55 : 68)), Dark, 5*s, 0);
                label(state.title, infoX, top-12, 21, White);
                label(state.score, infoX, top+11, 15, GoldText);
                label(state.status, infoX, top+33, 14, Soft);
                label(state.placementStep, infoX, top+52, 14, Soft);
                if (state.phase == Stage::Aim && state.ownTurn) {
                    const auto x = view->size.x / (2.f*s) - 23;
                    const auto height = view->size.y / s * .514f;
                    const auto half = height*.5f;
                    rect(list, point(x-9,-half), point(x+9,half), Dark, 4*s, 0);
                    const auto fill = std::clamp(state.power,0.f,1.f) * (height-4.f);
                    if (fill > 0) rect(list, point(x-7,half-2-fill), point(x+7,half-2), Green, 3*s, 0);
                    label(state.putt ? "Putter  [Q]" : "Iron  [Q]", x-28, -half-15, 15, White);
                }
            } else if (!state.status.empty()) label(state.status,0,33,16,White);
            if (!state.message.empty()) label(state.message, 0, top + 72, 17, GoldText);
            if (auto* camera = SceneCamera(); camera && (!state.trajectory.empty() || !state.ballTrail.empty())) {
                const auto project = [&](Point world) -> std::optional<Vec2> {
                    float x{}, y{}, z{};
                    if (camera->WorldPtToScreenPt3(world, x, y, z, .001f) && std::isfinite(x) && std::isfinite(y))
                        return screen({x, 1-y});
                    return {};
                };
                struct Mask { Vec2 center, radius; };
                std::array<Mask, 2> masks{};
                std::size_t maskCount{};
                for (const auto& ball : state.ballCenters) {
                    if (!ball) continue;
                    const auto center = project(*ball);
                    if (!center) continue;
                    Vec2 squared{};
                    for (const auto axis : {Point{BallMeshRadius,0,0}, Point{0,BallMeshRadius,0}, Point{0,0,BallMeshRadius}}) {
                        const auto plus = project(*ball + axis);
                        const auto minus = project(*ball - axis);
                        if (!plus || !minus) continue;
                        const auto x = (plus->x - minus->x) * .5f;
                        const auto y = (plus->y - minus->y) * .5f;
                        squared.x += x*x;
                        squared.y += y*y;
                    }
                    masks[maskCount++] = {*center, {std::sqrt(squared.x), std::sqrt(squared.y)}};
                }
                const auto segment = [&](Vec2 a, Vec2 b, unsigned color, float width) {
                    const Vec2 delta{b.x-a.x,b.y-a.y};
                    if (std::hypot(delta.x, delta.y) < .01f) return;
                    std::array<std::pair<float,float>, 4> visible{{{0.f,1.f}}};
                    std::size_t count = 1;
                    for (std::size_t i = 0; i < maskCount; ++i) {
                        const auto& mask = masks[i];
                        const auto rx = mask.radius.x + width;
                        const auto ry = mask.radius.y + width;
                        const Vec2 from{(a.x-mask.center.x)/rx,(a.y-mask.center.y)/ry};
                        const Vec2 dir{delta.x/rx,delta.y/ry};
                        const auto aa = dir.x*dir.x + dir.y*dir.y;
                        const auto bb = from.x*dir.x + from.y*dir.y;
                        const auto cc = from.x*from.x + from.y*from.y - 1.f;
                        const auto discriminant = bb*bb - aa*cc;
                        if (discriminant <= 0.f) continue;
                        const auto root = std::sqrt(discriminant);
                        const auto enter = (-bb-root)/aa, leave = (-bb+root)/aa;
                        std::array<std::pair<float,float>, 4> clipped{};
                        std::size_t kept{};
                        for (std::size_t j = 0; j < count; ++j) {
                            const auto [lo,hi] = visible[j];
                            if (lo < std::min(hi, enter)) clipped[kept++] = {lo,std::min(hi,enter)};
                            if (std::max(lo, leave) < hi) clipped[kept++] = {std::max(lo,leave),hi};
                        }
                        visible = clipped;
                        count = kept;
                    }
                    for (std::size_t i = 0; i < count; ++i) {
                        const auto [lo,hi] = visible[i];
                        line(list, {a.x+delta.x*lo,a.y+delta.y*lo}, {a.x+delta.x*hi,a.y+delta.y*hi}, color, width);
                    }
                };
                const auto drawPath = [&](std::size_t size, auto sample, bool trail) {
                    std::optional<Vec2> previous;
                    for (std::size_t i = 0; i < size; ++i) {
                        const auto [world, opacity] = sample(i);
                        const auto current = project(world + Point{0,0,BallVisualLift});
                        if (previous && current) {
                            const auto t = float(i) / float(size - 1);
                            const auto width = trail ? std::lerp(.6f, 1.8f, t) : std::lerp(1.5f, .65f, t);
                            const auto alpha = trail ? unsigned(std::lerp(35.f,220.f,t)) : unsigned(231.f * opacity);
                            segment(*previous, *current, (alpha << 24) | (trail ? 0xffffffu : 0xebf2d9u), width * s);
                        }
                        previous = current;
                    }
                };
                drawPath(state.trajectory.size(), [&](std::size_t i) { return state.trajectory[i]; }, false);
                drawPath(state.ballTrail.size(), [&](std::size_t i) { return PathSample{state.ballTrail[i]}; }, true);
            }
            if (state.placementPoint) {
                const auto p = screen(*state.placementPoint);
                const auto color = state.placementValid ? Green : 0xff7373ff;
                Vec2 previous{p.x + 12*s, p.y};
                for (unsigned i = 1; i <= 16; ++i) {
                    const auto angle = Tau * i / 16;
                    const Vec2 next{p.x + 12*s*std::cos(angle), p.y + 5*s*std::sin(angle)};
                    line(list, previous, next, color, 1.8f*s);
                    previous = next;
                }
                const auto x = (p.x-center.x)/s;
                const auto y = (p.y-center.y)/s;
                label(state.phase == Stage::Tee ? "Tee / ball" : "Cup / flag", x, y + 18, 14, color);
            }
            if (state.holeMarker) {
                const auto p = screen(*state.holeMarker);
                line(list,{p.x-6*s,p.y},{p.x,p.y+7*s},White,1.6f*s);
                line(list,{p.x+6*s,p.y},{p.x,p.y+7*s},White,1.6f*s);
            }

        }

        void Disc(void* draw, Vec2 center, float radius, unsigned color)
        {
            for (unsigned i = 0; i < 20; ++i) {
                const auto edge = [&](unsigned n) {
                    const auto angle = Tau * float(n) / 20.f;
                    return Vec2{center.x + radius * std::cos(angle), center.y + radius * std::sin(angle)};
                };
                triangle(draw, center, edge(i), edge(i + 1), color);
            }
        }

        void PlayIcon(void* draw, Vec2 origin, float scale, unsigned mode)
        {
            constexpr unsigned mint = 0xffacec92, pale = 0xffedf4e9;
            const auto at = [&](float x, float y) { return Vec2{origin.x + x*scale,origin.y + y*scale}; };
            const auto stroke = [&](float x, float y, float u, float v) { line(draw, at(x,y),at(u,v),mint,2.f*scale); };
            const auto player = [&](float x, unsigned color) {
                Disc(draw,at(x,-5),3.3f*scale,color);
                rect(draw,at(x-5,0),at(x+5,8),color,3.f*scale,0);
            };
            switch (mode) {
            case 0:
                player(-6,pale);
                player(6,mint);
                break;
            case 1:
                stroke(-9,10,-9,-10);
                triangle(draw,at(-8,-10),at(3,-6),at(-8,-2),mint);
                player(6,pale);
                break;
            case 2:
                rect(draw,at(-10,-6),at(10,8),mint,4.f*scale,0);
                Disc(draw,at(-4,0),1.7f*scale,0xff25362a);
                Disc(draw,at(4,0),1.7f*scale,0xff25362a);
                stroke(0,-6,0,-11);
                Disc(draw,at(0,-11),2.f*scale,pale);
                break;
            case 3:
                stroke(-8,-5,0,7); stroke(0,7,8,-5); stroke(-8,-5,8,-5);
                Disc(draw,at(-8,-5),3.5f*scale,pale);
                Disc(draw,at(8,-5),3.5f*scale,pale);
                Disc(draw,at(0,7),3.5f*scale,mint);
                break;
            }
        }

        void StyleIcon(void* draw, Vec2 origin, float scale, unsigned group, unsigned option)
        {
            const auto at = [&](float x, float y) { return Vec2{origin.x + x*scale, origin.y + y*scale}; };
            constexpr unsigned blue = 0xffefaa61, red = 0xff615afa, rim = 0xffc6b7a3;
            if (group == 0) {
                const auto finish = option == 0 ? 0xff91c4eb : option == 1 ? 0xffd8d8db : 0xff918b9a;
                line(draw,at(6,-9),at(-4,6),finish,2.3f*scale);
                line(draw,at(-4,6),at(6,9),finish,4.f*scale);
                line(draw,at(6,-9),at(3,-5),0xff8c6852,3.f*scale);
            } else if (group == 1) {
                line(draw,at(-6,-9),at(-6,10),rim,1.5f*scale);
                Disc(draw,at(-6,10),2.1f*scale,rim);
                const auto upper = option == 2 ? blue : White;
                triangle(draw,at(-5,-9),at(9,-5),at(-5,-4),upper);
                triangle(draw,at(-5,-4),at(9,-5),at(-5,1),option == 2 ? red : upper);
            } else {
                if (option) Disc(draw,origin,11.f*scale,option == 2 ? 0x407f9aff : 0x40ffffff);
                Disc(draw,origin,8.f*scale,option == 2 ? blue : option == 1 ? White : 0xffb8bdbc);
                if (option == 2) {
                    for (unsigned i = 0; i < 10; ++i) {
                        const float a = std::numbers::pi_v<float> * i / 10.f;
                        const float b = std::numbers::pi_v<float> * (i+1) / 10.f;
                        triangle(draw,origin,at(8*std::cos(a),8*std::sin(a)),at(8*std::cos(b),8*std::sin(b)),red);
                    }
                }
                Disc(draw,at(-2.5f,-3),2.f*scale,0xaaffffff);
            }
        }

        void __stdcall Play()
        {
            const bool custom = windowList && itemMin && rect && line && triangle && font && fontSize && text && measure;
            constexpr float gap = 9.f;
            Vec2 available{540,0};
            if (region) region(&available);
            const float width = std::max(1.f,available.x);
            const float em = fontSize ? fontSize() : 20.f;
            constexpr unsigned mint = 0xffacec92, greenDark = 0xff2d4637;
            const auto drawCard = [&](Vec2 size, const char* title, const char* detail,
                unsigned group, unsigned option, bool selected) {
                if (!custom) return;
                auto* draw = windowList();
                if (!draw) return;
                Vec2 p{};
                itemMin(&p);
                const bool hover = itemHovered && itemHovered(0);
                const bool held = itemActive && itemActive();
                const Vec2 end{p.x+size.x,p.y+size.y};
                rect(draw,p,end,selected ? mint : hover ? 0xff6c8b77 : 0xff46584c,9.f,0);
                rect(draw,{p.x+1,p.y+1},{end.x-1,end.y-1},
                    held ? 0xff486454 : selected ? greenDark : hover ? 0xff354c3e : 0xff26382f,8.f,0);
                const auto centerText = [&](const char* value, float y, float scale, unsigned color) {
                    Vec2 measured{};
                    measure(&measured,value,nullptr,false,-1.f);
                    const auto wanted = std::min(scale, (size.x-12.f) / std::max(measured.x,1.f));
                    if (wanted <= 0.f) return;
                    text(draw,font(),em*wanted,{p.x+(size.x-measured.x*wanted)*.5f,p.y+y},color,value,nullptr,0.f,nullptr);
                };
                const Vec2 iconCenter{p.x+size.x*.5f,p.y+size.y*.32f};
                const auto scale = std::min(size.x/31.f,group == 3 ? 1.55f : 1.70f);
                if (group == 3) PlayIcon(draw,iconCenter,scale,option);
                else StyleIcon(draw,iconCenter,scale,group,option);
                centerText(title,size.y*(detail ? .54f : .63f),detail ? .90f : .82f,White);
                if (detail) centerText(detail,size.y*.77f,.64f,0xffbbcfbf);
                if (selected && size.x >= 52.f) {
                    Disc(draw,{end.x-13,p.y+13},5.f,0xff496853);
                    Disc(draw,{end.x-13,p.y+13},3.f,mint);
                }
            };
            constexpr std::array modes{"Local","Call Someone","Vs. CPU","1P/2P"};
            constexpr std::array descriptions{"Shared controls","Play with an NPC","Computer opponent","Online via SkyBridge"};
            const unsigned modeColumns = !sameLine || width < 258.f ? 1 : width < 630.f ? 2 : 4;
            const Vec2 modeSize{std::max(1.f,(width-gap*(modeColumns-1))/modeColumns),std::max(108.f,em*4.8f)};
            for (unsigned i = 0; i < modes.size(); ++i) {
                if (i % modeColumns) sameLine(0,gap);
                const auto id = std::string(custom ? "##" : "") + modes[i];
                if (button(id.c_str(),modeSize)) {
                    if (auto* window = getMain ? getMain() : nullptr) window->IsOpen = false;
                    SKSE::GetTaskInterface()->AddTask([i] { Start(static_cast<Mode>(i)); });
                }
                drawCard(modeSize,modes[i],descriptions[i],3,i,false);
            }

            if (dummy) dummy({0,10});
            const auto center = [&](float wanted) {
                if (cursor && moveCursor) moveCursor(cursor() + (width-wanted)*.5f);
            };
            const auto controlsWidth = std::min(width,260.f);
            if (slider && itemWidth) {
                center(controlsWidth);
                itemWidth(controlsWidth);
                auto rounds = configuredRounds.load();
                if (slider("##SkyGolfRounds",&rounds,int(MinHoles),int(MaxHoles),"Rounds: %d",0)) {
                    configuredRounds = rounds;
                    WritePrivateProfileStringW(L"Gameplay",L"Rounds",std::to_wstring(rounds).c_str(),Ini);
                }
            }
            center(controlsWidth);
            if (button("Leave Match",{controlsWidth,std::max(33.f,em*1.5f)})) SKSE::GetTaskInterface()->AddTask(Forfeit);
            if (dummy) dummy({0,12});

            constexpr std::array headings{"Club","Flag","Ball"};
            constexpr const char* choices[3][3]{
                {"Light wood","Iron","Black"}, {"White","White glow","Blue / Red"},
                {"White","White glow","Blue / Red glow"}};
            const unsigned styleColumns = !sameLine || width < 225.f ? 1 : 3;
            const Vec2 styleSize{std::max(1.f,(width-gap*(styleColumns-1))/styleColumns),std::max(78.f,em*3.7f)};
            for (unsigned group = 0; group < headings.size(); ++group) {
                if (labelText) labelText(headings[group],nullptr);
                for (unsigned option = 0; option < 3; ++option) {
                    if (option % styleColumns) sameLine(0,gap);
                    const bool selected = styles[group] == option;
                    const auto id = (custom ? std::string{} : (selected ? "Selected: " : "") + std::string(choices[group][option])) +
                        "##style" + std::to_string(group) + "_" + std::to_string(option);
                    const bool clicked = button(id.c_str(),styleSize);
                    if (clicked) {
                        styles[group] = option;
                        WritePrivateProfileStringW(L"Appearance",styleKeys[group],std::to_wstring(option).c_str(),Ini);
                    }
                    drawCard(styleSize,choices[group][option],nullptr,group,option,selected || clicked);
                }
                if (dummy) dummy({0,5});
            }
        }

        void __stdcall Debug()
        {
            bool value = debugEnabled;
            if (checkbox("Debug Logs", &value)) {
                debugEnabled = value;
                WritePrivateProfileStringW(L"Debug", L"Logs", value ? L"1" : L"0", Ini);
                spdlog::set_level(value ? spdlog::level::debug : spdlog::level::warn);
            }
        }

        void Register()
        {
            const auto module = GetModuleHandleW(L"SKSEMenuFramework.dll");
            if (!module) { SKSE::log::error("SKSE Menu Framework is required"); return; }
            const auto bind = [&](auto& target, const char* symbol) {
                target = reinterpret_cast<std::remove_reference_t<decltype(target)>>(GetProcAddress(module, symbol));
            };
            void (*add)(const char*, Render){};
            MenuWindow* (*addWindow)(Render){};
            bind(add,"AddSectionItem"); bind(addWindow,"AddWindow"); bind(getMain,"GetMainWindow");
            bind(button,"igButton"); bind(checkbox,"igCheckbox");
            bind(slider,"igSliderInt"); bind(itemWidth,"igSetNextItemWidth");
            bind(region,"igGetContentRegionAvail"); bind(cursor,"igGetCursorPosX");
            bind(moveCursor,"igSetCursorPosX"); bind(sameLine,"igSameLine");
            bind(dummy,"igDummy"); bind(labelText,"igTextUnformatted");
            bind(viewport,"igGetMainViewport"); bind(foreground,"igGetForegroundDrawList_Nil");
            bind(windowList,"igGetWindowDrawList"); bind(itemMin,"igGetItemRectMin");
            bind(itemHovered,"igIsItemHovered"); bind(itemActive,"igIsItemActive");
            bind(rect,"ImDrawList_AddRectFilled"); bind(line,"ImDrawList_AddLine"); bind(triangle,"ImDrawList_AddTriangleFilled");
            bind(addImage,"ImDrawList_AddImage");
            bind(font,"igGetFont"); bind(fontSize,"igGetFontSize"); bind(text,"ImDrawList_AddText_FontPtr");
            bind(measure,"igCalcTextSize");
            if (add && button && checkbox) {
                add("SkyGolf/Play", Play);
                add("SkyGolf/Debug", Debug);
            }
            if (addWindow && viewport && foreground && rect && line && font && fontSize && text && measure) {
                overlay = addWindow(Draw);
                if (overlay) overlay->BlockUserInput = false;
            } else SKSE::log::error("SkyGolf HUD exports unavailable");
        }
    }

    void UpdateSceneProps()
    {
        auto& ball0 = game.worldProps[0];
        auto& ball1 = game.worldProps[1];
        auto& flag = game.worldProps[2];
        auto& club = game.worldProps[3];
        const bool placing = game.phase == Stage::Tee || game.phase == Stage::Cup;
        if (placing) {
            const Point lift{0,0,Radius+3+BallVisualLift};
            if (game.phase == Stage::Tee && game.placementHit) ball0.Draw(BallMesh(SetupSide()),game.candidate+lift);
            else if (game.phase == Stage::Cup) ball0.Draw(BallMesh(SetupSide()),game.tee+lift);
            else ball0.Clear();
            ball1.Clear();
            if (game.phase == Stage::Cup && game.placementHit) flag.Draw(FlagMesh(SetupSide()),game.candidate);
            else flag.Clear();
            club.Clear();
            return;
        }
        if (game.phase != Stage::Arrive && game.phase != Stage::Aim && game.phase != Stage::Swing &&
            game.phase != Stage::Flight && game.phase != Stage::Cinema) {
            ClearProps(game.worldProps);
            return;
        }

        flag.Draw(FlagMesh(game.side),game.cup);
        if (flag.node) {
            static const auto windOrigin = Clock::now();
            const auto wind = std::chrono::duration<float>(Clock::now() - windOrigin).count();
            static const std::array<RE::BSFixedString, 6> panels{
                "FlagCloth0", "FlagCloth1", "FlagCloth2", "FlagCloth3", "FlagCloth4", "FlagCloth5"};
            constexpr auto panelWidth = 22.f / panels.size();
            Point pivot{};
            for (unsigned i = 0; i < panels.size(); ++i) {
                const auto phase = wind * 4.2f - float(i) * .74f;
                const auto sway = .11f * std::sin(wind * 2.1f) + (.05f + .038f * float(i)) * std::sin(phase);
                RE::NiMatrix3 rotation;
                rotation.MakeRotation(sway, {0,0,1});
                if (auto* panel = flag.node->GetObjectByName(panels[i])) {
                    panel->local.rotate = rotation;
                    panel->local.translate = pivot - rotation * Point{panelWidth * float(i),0,0};
                    RE::NiUpdateData update{};
                    panel->Update(update);
                }
                pivot += rotation * Point{panelWidth,0,0};
            }
            flag.node->UpdateWorldBound();
        }
        for (unsigned side=0; side<2; ++side) {
            auto& model = game.worldProps[side];
            const auto& seat = game.seats[side];
            if (seat.finished || (side != game.side && seat.ball.GetDistance(game.seats[game.side].ball) <= .25f)) {
                model.Clear();
                continue;
            }
            const auto& rotation = game.phase == Stage::Flight && side == game.side ? game.flight.rotation : seat.ballRotation;
            model.Draw(BallMesh(side),seat.ball + Point{0,0,BallVisualLift},rotation);
        }
        if (game.clubVisual && (game.phase == Stage::Aim || game.phase == Stage::Swing || game.phase == Stage::Flight)) {
            const auto& pose = *game.clubVisual;
            club.Draw(ClubMesh(pose.putter),pose.grip - pose.direction*(4.f*ClubScale),
                ClubBasis(pose.right,pose.direction),ClubScale);
        } else club.Clear();
    }

    void Publish()
    {
        if (Player() && Player()->Is3DLoaded()) UpdateSceneProps();
        if (!menu::overlay) return;
        Hud view;
        view.phase = game.phase;
        if (Clock::now() < notificationUntil) view.message = notification;
        if (game.phase == Stage::Idle) {
            if (AimedInvitation()) view.status = "Activate  ·  Join SkyGolf";
        } else if (game.phase == Stage::Lobby) {
            view.title = "Waiting for player";
            view.status = "Another player can activate the tee.  [F10] Leave";
        } else if (game.phase == Stage::Joining) {
            view.title = "Joining SkyGolf";
            view.status = "Waiting for the host...";
        } else if (game.phase == Stage::Wager) {
            view.gold = Gold() ? std::max(0, Player()->GetItemCount(Gold())) : 0;
            view.offer = game.reserved ? game.stake : wagerDraft;
            view.offered = game.localOffer.has_value();
            view.otherOffered = game.remoteOffer.has_value();
            view.otherOffer = WagerGold(game.remoteOffer.value_or(0));
            view.holes = game.holeLimit;
            view.reserved = game.reserved;
        } else {
            if (game.phase == Stage::Finished) {
                const auto winner = game.closingCode & 3;
                if (!game.refunded) {
                    view.title = "Confirming result...";
                } else if (winner >= 1 && winner <= 2) {
                    view.resultTitle = "Winner";
                    view.winnerSide = winner - 1;
                    view.winner = WinnerName(view.winnerSide);
                } else {
                    view.resultTitle = game.hole >= game.holeLimit ? "Match tied" : "Match ended";
                }
                view.completedHoles = std::min(game.hole, game.holeLimit);
                for (unsigned side = 0; side < 2; ++side) {
                    view.points[side] = game.seats[side].points;
                    view.holeScores[side] = game.seats[side].scores;
                }
            } else view.title = "Hole " + std::to_string(game.hole + 1) + " / " + std::to_string(game.holeLimit);
            view.score = std::format("P1 {} / {} pt    P2 {} / {} pt", game.seats[0].count,
                game.seats[0].points, game.seats[1].count, game.seats[1].points);
            if (game.paused) view.status = "Reconnecting...";
            else switch (game.phase) {
            case Stage::Tee:
            case Stage::Cup:
                view.status = std::format("WASD  |  Shift {:.1f}x (scroll)  |  Activate", game.placementBoost);
                view.placementStep = game.phase == Stage::Tee ? "1 / 2  ·  Place the tee and ball" : "2 / 2  ·  Place the cup and flag";
                break;
            case Stage::WaitCourse: view.status = "Opponent is placing the tee and the hole"; break;
            case Stage::Arrive: view.status = "Moving players to the ball"; break;
            case Stage::Aim:
                view.ownTurn = (!Online() || game.localSide == game.side) && !ComputerTurn();
                view.armed = game.armed;
                view.putt = game.putt;
                view.power = game.strength;
                view.status = view.ownTurn ? (game.armed ? "Release to strike" : "F: camera | Hold LMB to shoot | Space: give up") :
                    (ComputerOpponent() ? (game.opponentName.empty() ? "CPU is lining up a shot" : game.opponentName + " is lining up a shot") : "Watch the opposing player");
                if (view.ownTurn && !game.armed && game.seats[game.side ^ 1].conceded) {
                    view.status = std::format("{} shots left | Space: give up", SoloLimit - game.seats[game.side].soloShots);
                }
                break;
            case Stage::Flight: view.status = "Ball in play"; break;
            case Stage::Cinema: view.status = "Activate to skip"; break;
            case Stage::Finished:
                if (game.stake && game.refunded) {
                    view.status = game.closingCode ? "Pot  " + std::to_string(game.stake * 2) + " gold" :
                        "Wager returned";
                }
                break;
            default: break;
            }
        }
        if ((game.phase == Stage::Tee || game.phase == Stage::Cup) && game.placementHit) {
            view.placementPoint = menu::Screen(game.candidate + Point{0,0,1.2f});
            view.placementValid = game.teePickValid;
        }
        if (game.showBeacon) {
            view.holeMarker = menu::Screen(game.cup + Point{0,0,65});
            if (!view.holeMarker && game.phase == Stage::Aim) {
                Point eye{}, ray{};
                if (AimRay(eye, ray)) {
                    const auto direction = Unit(game.cup - eye);
                    const auto across = direction.Dot(Unit({ray.y,-ray.x,0}));
                    view.holeMarker = Vec2{across < 0 ? .028f : .972f, .48f};
                }
            }
        }
        view.trajectory = game.trajectory;
        for (unsigned side = 0; side < game.seats.size(); ++side) {
            if (game.worldProps[side].node && !game.seats[side].finished)
                view.ballCenters[side] = game.seats[side].ball + Point{0,0,BallVisualLift};
        }
        if (game.phase == Stage::Flight && game.flight.result == Outcome::Moving && game.ballTrail.size() > 1) {
            auto point = game.ballTrail.rbegin();
            view.ballTrail.push_back(*point);
            float remaining = 42.f;
            for (++point; point != game.ballTrail.rend(); ++point) {
                const auto delta = *point - view.ballTrail.back();
                const auto length = delta.Length();
                if (length < .01f) continue;
                if (length >= remaining) {
                    view.ballTrail.push_back(view.ballTrail.back() + delta * (remaining / length));
                    break;
                }
                view.ballTrail.push_back(*point);
                remaining -= length;
            }
            std::ranges::reverse(view.ballTrail);
        }
        if (game.phase == Stage::Calling) view.status = "Calling " + game.opponentName + "...";
        const bool show = !view.title.empty() || !view.resultTitle.empty() || !view.status.empty() ||
            !view.message.empty() || view.phase == Stage::Wager;
        {
            std::lock_guard lock(menu::hudLock);
            menu::hud = std::move(view);
        }
        menu::overlay->IsOpen = show;
    }

    struct Input : RE::BSTEventSink<RE::InputEvent*>
    {
        std::optional<std::pair<RE::INPUT_DEVICE, unsigned>> chargeButton;

        RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* events,
            RE::BSTEventSource<RE::InputEvent*>*) override
        {
            if (!events) return RE::BSEventNotifyControl::kContinue;
            auto* window = menu::getMain ? menu::getMain() : nullptr;
            auto* ui = RE::UI::GetSingleton();
            if ((window && window->IsOpen) || (ui && ui->GameIsPaused())) {
                chargeButton.reset();
                game.armed = false;
                menu::keys.fill(false);
                return RE::BSEventNotifyControl::kContinue;
            }
            if (!game.armed || !CanStrike()) {
                chargeButton.reset();
                game.armed = false;
            }
            for (auto* e = *events; e; e = e->next) {
                if (CanStrike()) {
                    if (const auto* stick = e->AsThumbstickEvent(); stick && stick->IsRight()) {
                        game.aimStick = {std::abs(stick->xValue) > .16f ? stick->xValue : 0.f,
                            std::abs(stick->yValue) > .16f ? stick->yValue : 0.f, 0.f};
                        game.aimStickUntil = Clock::now() + 150ms;
                    }
                    if (const auto* motion = e->AsMouseMoveEvent()) {
                        game.yaw = std::remainder(game.yaw + motion->mouseInputX * .003f, Tau);
                        if (!game.overhead)
                            game.aimPitch = std::clamp(game.aimPitch - motion->mouseInputY * .003f, -MaxAimPitch, MaxAimPitch);
                    }
                }
                if (game.phase == Stage::Cinema) {
                    if (const auto* motion = e->AsMouseMoveEvent())
                        game.viewOrbit = std::remainder(game.viewOrbit + motion->mouseInputX * .004f, Tau);
                }
                if (game.phase == Stage::Tee || game.phase == Stage::Cup) {
                    auto* camera = RE::PlayerCamera::GetSingleton();
                    if (const auto* motion = e->AsMouseMoveEvent(); motion && camera && camera->IsInFreeCameraMode()) {
                        auto* state = static_cast<RE::FreeCameraState*>(camera->currentState.get());
                        state->rotation.y = std::remainder(state->rotation.y + motion->mouseInputX * .003f, Tau);
                        state->rotation.x = std::clamp(state->rotation.x + motion->mouseInputY * .003f, -1.53f, 1.53f);
                    }
                }
                if (game.phase == Stage::Wager) {
                    if (const auto* motion = e->AsMouseMoveEvent()) {
                        menu::wagerX = std::clamp(menu::wagerX.load() + motion->mouseInputX, -238, 238);
                        menu::wagerY = std::clamp(menu::wagerY.load() + motion->mouseInputY, -120, 120);
                    }
                }
                const auto* b = e->AsButtonEvent();
                if (!b) continue;
                const auto key = b->GetIDCode();
                const bool keyboard = b->GetDevice() == RE::INPUT_DEVICE::kKeyboard;
                if (keyboard && key < menu::keys.size()) menu::keys[key] = b->IsPressed();
                const auto isAction = b->QUserEvent() == RE::UserEvents::GetSingleton()->activate;
                const auto mouse = b->GetDevice() == RE::INPUT_DEVICE::kMouse && key == 0;
                const auto source = std::pair{b->GetDevice(), key};
                if (chargeButton == source && b->IsUp()) {
                    chargeButton.reset();
                    if (CanStrike() && game.armed) {
                        bool rising{};
                        game.strength = HeldPower(&rising);
                        game.armed = false;
                        BeginLocalSwing(EncodeShot(game.yaw, game.strength, game.putt, game.overhead ? 0.f : game.aimPitch), true, rising);
                    }
                    continue;
                }
                using MouseKey = RE::BSWin32MouseDevice::Key;
                if (b->GetDevice() == RE::INPUT_DEVICE::kMouse && (key == MouseKey::kWheelUp || key == MouseKey::kWheelDown) &&
                    b->IsPressed()) {
                    const bool wheelUp = key == MouseKey::kWheelUp;
                    if (game.phase == Stage::Tee || game.phase == Stage::Cup) {
                        game.placementBoost = std::clamp(game.placementBoost + (wheelUp ? .2f : -.2f), 1.f, 8.f);
                        continue;
                    }
                    if (CanStrike() && !game.overhead) {
                        game.aimZoom = std::clamp(game.aimZoom * (wheelUp ? .88f : 1.f / .88f), 34.f, 205.f);
                        continue;
                    }
                }
                if (!b->IsDown()) continue;
                if (keyboard && key == 0x21 && CanStrike()) {
                    game.overhead = !game.overhead;
                    game.followTarget.reset();
                    continue;
                }
                if (keyboard && key == 0x39 && CanStrike()) {
                    chargeButton.reset();
                    if (Online()) link.Queue(Kind::Ready, ConcedeHoleFlag | game.revision);
                    ConcedeHole();
                    continue;
                }
                if ((isAction || (keyboard && key == 0x12) || mouse) && CanStrike()) {
                    if (!chargeButton) {
                        chargeButton = source;
                        game.armed = true;
                        game.since = Clock::now();
                    }
                    continue;
                }
                if ((isAction || (keyboard && key == 0x12) || mouse) &&
                    (game.phase != Stage::Idle || (!mouse && AimedInvitation()))) {
                    const auto phase = game.phase;
                    SKSE::GetTaskInterface()->AddTask([phase] { if (game.phase == phase) menu::Action(); });
                } else if (keyboard && key == 0x10 && CanStrike() && !game.armed) {
                    game.putt = !game.putt;
                } else if (keyboard && key == 0x44) SKSE::GetTaskInterface()->AddTask(Forfeit);
                else if (keyboard && game.phase == Stage::Wager) {
                    if (key == 0x1c) SKSE::GetTaskInterface()->AddTask([] { ApplyOffer(wagerDraft); });
                    else if (key == 0x0c || key == 0x0d) {
                        const auto delta = key == 0x0c ? -10 : 10;
                        wagerDraft = static_cast<unsigned>(std::clamp(static_cast<int>(wagerDraft) + delta,
                            0, std::min(100000, Gold() ? Player()->GetItemCount(Gold()) : 0)));
                    }
                }
            }
            return RE::BSEventNotifyControl::kContinue;
        }
    };

    struct GolfPlayerControls
    {
        static RE::BSEventNotifyControl Process(RE::PlayerControls* controls, RE::InputEvent* const* events,
            RE::BSTEventSource<RE::InputEvent*>* source)
        {
            auto* ui = RE::UI::GetSingleton();
            const auto* menuWindow = menu::getMain ? menu::getMain() : nullptr;
            const bool playing = game.cameraOwned && game.phase >= Stage::Arrive && game.phase <= Stage::Cinema;
            if (!playing || !events || (ui && ui->GameIsPaused()) || (menuWindow && menuWindow->IsOpen))
                return process(controls, events, source);

            // Keep the original batch visible to the golf input sink and other input consumers.
            struct RestoreLinks
            {
                std::vector<std::pair<RE::InputEvent**, RE::InputEvent*>> saved;
                ~RestoreLinks()
                {
                    for (const auto& [link, event] : std::views::reverse(saved)) *link = event;
                }
            };
            auto* head = *events;
            RestoreLinks restore;
            const auto* actions = RE::UserEvents::GetSingleton();
            for (auto** link = &head; auto* event = *link;) {
                const auto* button = event->AsButtonEvent();
                const bool leftClick = button && button->GetDevice() == RE::INPUT_DEVICE::kMouse &&
                    button->GetIDCode() == RE::BSWin32MouseDevice::Key::kLeftButton;
                if (button && (leftClick || (actions && (button->QUserEvent() == actions->readyWeapon ||
                    button->QUserEvent() == actions->rightAttack || button->QUserEvent() == actions->leftAttack ||
                    button->QUserEvent() == actions->dualAttack)))) {
                    restore.saved.emplace_back(link, event);
                    *link = event->next;
                } else {
                    link = &event->next;
                }
            }
            return head ? process(controls, &head, source) : RE::BSEventNotifyControl::kContinue;
        }

        static void Install()
        {
            REL::Relocation<std::uintptr_t> vtable{RE::VTABLE_PlayerControls[0]};
            process = vtable.write_vfunc(1, Process);
        }

        static inline REL::Relocation<decltype(Process)> process;
    };

    struct GolfFreeCamera
    {
        static bool OwnsCamera()
        {
            return game.cameraOwned && (game.phase == Stage::Tee || game.phase == Stage::Cup ||
                game.phase == Stage::Arrive || game.phase == Stage::Aim || game.phase == Stage::Swing || game.phase == Stage::Flight || game.phase == Stage::Cinema);
        }
        static void Update(RE::FreeCameraState* state, RE::BSTSmartPointer<RE::TESCameraState>& next)
        {
            if (!OwnsCamera()) { update(state, next); return; }
            state->verticalDirection = 0;
            state->zUpDown = {};
            auto* camera = RE::PlayerCamera::GetSingleton();
            camera->rotationInput = {};
            camera->translationInput = {};
            camera->zoomInput = 0.f;
            if ((game.phase == Stage::Tee || game.phase == Stage::Cup) && game.placementFov)
                camera->GetRuntimeData2().worldFOV = *game.placementFov;
            if (auto& root = camera->cameraRoot; root) {
                RE::NiQuaternion rotation;
                state->GetRotation(rotation);
                root->local.translate = root->parent ? root->parent->world.Invert() * state->translation : state->translation;
                const auto basis = rotation.ToRotation();
                root->local.rotate = root->parent ? root->parent->world.rotate.Transpose() * basis : basis;
                RE::NiUpdateData updateData{};
                root->Update(updateData);
            }
        }
        static void UpdateLens(RE::NiCamera* lens, RE::NiUpdateData* data)
        {
            const auto* camera = RE::PlayerCamera::GetSingleton();
            if (!OwnsCamera() || !camera || !camera->IsInFreeCameraMode() || lens != SceneCamera()) {
                updateLens(lens,data);
                return;
            }
            if ((game.phase == Stage::Tee || game.phase == Stage::Cup) && game.placementFrustum) {
                auto& frustum = lens->GetRuntimeData2().viewFrustum;
                const auto& saved = *game.placementFrustum;
                frustum.fLeft = saved.fLeft;
                frustum.fRight = saved.fRight;
                frustum.fTop = saved.fTop;
                frustum.fBottom = saved.fBottom;
            }
            const auto* state = static_cast<RE::FreeCameraState*>(camera->currentState.get());
            const auto horizontal = Horizontal(state->rotation.y);
            const Point right{horizontal.y,-horizontal.x,0};
            const auto forward = horizontal * std::cos(state->rotation.x) + Point{0,0,-std::sin(state->rotation.x)};
            const auto up = right.Cross(forward);
            const auto world = RE::NiMatrix3{forward,up,right}.Transpose();
            const auto local = lens->local;
            lens->local.rotate = lens->parent ? lens->parent->world.rotate.Transpose() * world : world;
            lens->local.translate = lens->parent ? lens->parent->world.Invert() * state->translation : state->translation;
            updateLens(lens,data);
            lens->local = local;
        }
        static void Install()
        {
            REL::Relocation<std::uintptr_t> camera{RE::VTABLE_FreeCameraState[0]};
            REL::Relocation<std::uintptr_t> lens{RE::VTABLE_NiCamera[0]};
            update = camera.write_vfunc(3, Update);
            updateLens = lens.write_vfunc(0x30, UpdateLens);
        }
        static inline REL::Relocation<decltype(Update)> update;
        static inline REL::Relocation<decltype(UpdateLens)> updateLens;
    };

    void PlacementMovement()
    {
        if (game.phase != Stage::Tee && game.phase != Stage::Cup) return;
        auto* camera = RE::PlayerCamera::GetSingleton();
        if (!camera || !camera->IsInFreeCameraMode() || RE::UI::GetSingleton()->GameIsPaused()) return;
        const auto& keys = menu::keys;
        auto* state = static_cast<RE::FreeCameraState*>(camera->currentState.get());
        const auto level = Horizontal(state->rotation.y);
        const auto forward = level * std::cos(state->rotation.x) + Point{0,0,-std::sin(state->rotation.x)};
        const auto right = Point{level.y,-level.x,0};
        const auto direction = forward * static_cast<float>(keys[0x11] - keys[0x1f]) +
            right * static_cast<float>(keys[0x20] - keys[0x1e]) + Point{0,0,static_cast<float>(keys[0x39] - keys[0x2e])};
        const auto boost = keys[0x2a] || keys[0x36] ? game.placementBoost : 1.f;
        const auto next = state->translation + direction * (4.4f * boost);
        if (next.GetDistance(game.anchor) < 2600) state->translation = next;
    }

    void Save(SKSE::SerializationInterface* serializer)
    {
        const auto amount = game.escrow + loadedRefund.load();
        serializer->WriteRecord(0x45534352, 1, amount);
        if (serializer->OpenRecord(0x50524f50, 1)) {
            const auto write = [serializer](const Ref& ref) {
                if (ref && ref->IsDynamicForm()) serializer->WriteRecordData(ref->GetFormID());
            };
            for (const auto& model : game.models) write(model);
            write(game.transitMarker);
            write(game.npcMarker);
        }
    }

    void Load(SKSE::SerializationInterface* serializer)
    {
        std::uint32_t type{}, version{}, length{};
        while (serializer->GetNextRecordInfo(type, version, length)) {
            unsigned amount{};
            if (type == 0x45534352 && version == 1 && length == sizeof(amount) &&
                serializer->ReadRecordData(amount) == sizeof(amount) && amount <= 100000) loadedRefund = amount;
            if (type == 0x50524f50 && version == 1 && length <= 512 && length % sizeof(unsigned) == 0) {
                for (unsigned i = 0; i < length / sizeof(unsigned); ++i) {
                    unsigned old{}, current{};
                    if (serializer->ReadRecordData(old) != sizeof(old)) break;
                    if (serializer->ResolveFormID(old, current)) loadedProps.push_back(current);
                }
            }
        }
    }

    void OnMessage(SKSE::MessagingInterface::Message* message)
    {
        static Input input;
        switch (message->type) {
        case SKSE::MessagingInterface::kDataLoaded:
            menu::Register();
            GolfFreeCamera::Install();
            GolfPlayerControls::Install();
            RE::BSInputDeviceManager::GetSingleton()->PrependEventSink(&input);
            std::thread([] {
                for (;;) {
                    std::this_thread::sleep_for(16ms);
                    if (queued.exchange(true)) continue;
                    SKSE::GetTaskInterface()->AddTask([] {
                        if (auto* ui = RE::UI::GetSingleton(); ui && !ui->GameIsPaused()) {
                            PlacementMovement();
                            Tick();
                        }
                        queued.store(false);
                    });
                }
            }).detach();
            break;
        case SKSE::MessagingInterface::kPreLoadGame:
        case SKSE::MessagingInterface::kNewGame:
            Reset(false, false);
            ClearInvitations();
            menu::keys.fill(false);
            loadedRefund = 0;
            loadedProps.clear();
            break;
        default: break;
        }
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* skse)
{
    SKSE::Init(skse);
    if (REL::Module::IsVR()) return false;
    if (const auto directory = SKSE::log::log_directory()) {
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*directory / "SkyGolf.log").string(), true);
        spdlog::set_default_logger(std::make_shared<spdlog::logger>("SkyGolf", sink));
    }
    constexpr char defaults[] = "[Gameplay]\r\nRounds=3\r\n\r\n[Debug]\r\nLogs=0\r\n\r\n[Appearance]\r\nClub=1\r\nFlag=1\r\nBall=1\r\n";
    if (const auto ini = CreateFileW(golf::Ini, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, nullptr); ini != INVALID_HANDLE_VALUE) {
        DWORD written{};
        WriteFile(ini, defaults, sizeof(defaults) - 1, &written, nullptr);
        CloseHandle(ini);
    }
    golf::configuredRounds = std::clamp(int(GetPrivateProfileIntW(L"Gameplay", L"Rounds", golf::DefaultHoles, golf::Ini)),
        int(golf::MinHoles), int(golf::MaxHoles));
    golf::debugEnabled = GetPrivateProfileIntW(L"Debug", L"Logs", 0, golf::Ini) != 0;
    for (unsigned i = 0; i < golf::styles.size(); ++i)
        golf::styles[i] = std::min(2u, GetPrivateProfileIntW(L"Appearance", golf::styleKeys[i], 1, golf::Ini));
    spdlog::set_level(golf::debugEnabled ? spdlog::level::debug : spdlog::level::warn);
    spdlog::flush_on(spdlog::level::debug);
    if (auto* serialization = SKSE::GetSerializationInterface()) {
        serialization->SetUniqueID(0x53474f4c);
        serialization->SetSaveCallback(golf::Save);
        serialization->SetLoadCallback(golf::Load);
    }
    return SKSE::GetMessagingInterface()->RegisterListener(golf::OnMessage);
}
