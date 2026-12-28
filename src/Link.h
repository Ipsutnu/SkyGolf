#pragma once
#include "SkyBridgeAPI.h"

namespace golf
{
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    constexpr unsigned DefaultHoles = 3, LegacyWagerHoles = 9, MaxHoles = 18, MinHoles = 2;
    constexpr unsigned WagerGold(unsigned data) { return data & 0x1ffff; }
    constexpr unsigned WagerHoles(unsigned data) { return data < (1u << 17) ? LegacyWagerHoles : data >> 17; }
    constexpr unsigned EncodeWager(unsigned gold, unsigned holes)
    {
        return gold | ((holes == LegacyWagerHoles ? 0u : holes) << 17);
    }
    constexpr bool ValidWager(unsigned data)
    {
        return WagerGold(data) <= 100000 && WagerHoles(data) >= MinHoles && WagerHoles(data) <= MaxHoles;
    }

    constexpr unsigned JoinAccepted = 1u << 27;
    constexpr unsigned JoinTokenMask = (1u << 20) - 1;
    constexpr unsigned JoinRequestVersion = 1u << 23;
    constexpr unsigned JoinAcceptVersion = 1u << 20;
    constexpr unsigned EncodeJoinAccept(unsigned token, unsigned rounds)
    {
        return JoinAccepted | JoinAcceptVersion | (rounds << 22) | (token & JoinTokenMask);
    }
    constexpr unsigned AcceptedRounds(unsigned data, unsigned token)
    {
        if ((data & (JoinAccepted | JoinAcceptVersion)) != (JoinAccepted | JoinAcceptVersion) || (data & JoinTokenMask) != token) return 0;
        const auto rounds = (data >> 22) & 31;
        return rounds >= MinHoles && rounds <= MaxHoles ? rounds : 0;
    }

    constexpr unsigned NamePacket = (1u << 26) | (1u << 25);
    constexpr unsigned NameLast = 1u << 24;
    constexpr std::size_t NameLimit = 48;

    constexpr unsigned EncodeNameChunk(std::string_view chunk, bool last)
    {
        unsigned packet = NamePacket | (last ? NameLast : 0);
        for (std::size_t i = 0; i < chunk.size() && i < 3; ++i)
            packet |= unsigned(static_cast<unsigned char>(chunk[i])) << (8*i);
        return packet;
    }

    inline void AppendNameChunk(std::string& name, unsigned packet)
    {
        for (unsigned i = 0; i < 3 && name.size() < NameLimit; ++i) {
            const auto byte = static_cast<unsigned char>(packet >> (8*i));
            if (!byte) break;
            if (byte >= 32 && byte != 127) name.push_back(static_cast<char>(byte));
        }
    }

    enum class Kind : unsigned
    {
        LobbyX = 1, LobbyY, LobbyZ, Join, Heartbeat, Ack, Offer, Fund,
        CourseX, CourseY, CourseZ, Shot, ResultPosition, Result, Ready
    };
    struct Link
    {
        struct Out { Kind kind; unsigned value, serial; };
        const SkyBridge::API* api{};
        unsigned channel{}, session{}, peer{}, token{}, sent{}, received{};
        std::deque<Out> pending;
        Clock::time_point retry{}, seen{}, nextHeartbeat{}, pendingSince{};
        bool failed{};

        bool Connect()
        {
            if (!api) api = SkyBridge::Get();
            if (!api) return false;
            if (!channel) {
                channel = api->registerChannel(71, "skygolf");
                if (!channel) return false;
                for (unsigned i = 1; i <= 15; ++i) {

                    const auto importance = i <= 3 ? SkyBridge::Priority::Discovery : SkyBridge::Priority::Critical;
                    const SkyBridge::ReceiveRule rule{i & 15, importance, 0, 0, i <= 3 ? 1u : 0u};
                    if (!api->addReceiveRule(channel, &rule)) return false;
                }
            }
            return api->status() == SkyBridge::Status::Active;
        }

        bool Raw(Kind kind, unsigned value, unsigned id = 0)
        {
            if (!api || !channel) return false;
            const SkyBridge::Message packet{static_cast<unsigned>(kind) & 15, id ? id : session, value};
            const SkyBridge::SendOptions options{kind <= Kind::LobbyZ ? SkyBridge::Priority::Discovery :
                SkyBridge::Priority::Critical, peer};
            return api->send(channel, &packet, &options) == SkyBridge::SendResult::Queued;
        }

        void Queue(Kind kind, unsigned value)
        {
            if (pending.size() >= 24 || value >= (1u << 28)) {
                failed = true;
                return;
            }
            sent = sent % 127 + 1;
            pending.push_back({kind, value, sent});
        }

        void Clear()
        {
            if (api && channel) api->clear(channel, 0);
            session = peer = token = sent = received = 0;
            failed = false;
            pending.clear();
            retry = seen = nextHeartbeat = pendingSince = {};
        }

        template <class Discover, class Deliver>
        void Tick(Discover&& discover, Deliver&& deliver)
        {
            if (!api || !channel) return;
            SkyBridge::ReceivedPacket packet;
            while (api->receive(channel, &packet)) {
                if (!packet.actor || !packet.session || packet.data > SkyBridge::PayloadMask) continue;
                if (!packet.kind || packet.kind > 15) continue;
                const auto kind = static_cast<Kind>(packet.kind);
                if (kind <= Kind::Join) {
                    discover(kind, packet);
                    continue;
                }
                if (packet.session != session || !peer) continue;
                if (packet.actor != peer) {
                    if (kind != Kind::Heartbeat || !token || packet.data != token || Clock::now() - seen < 5500ms) continue;
                    peer = packet.actor;
                }
                if (kind == Kind::Heartbeat && packet.data != token) continue;
                seen = Clock::now();
                if (kind == Kind::Ack) {
                    if (!pending.empty() && pending.front().serial == packet.data) {
                        pending.pop_front();
                        retry = pendingSince = {};
                    }
                } else if (kind != Kind::Heartbeat) {
                    const auto serial = static_cast<unsigned>(packet.data >> 28);
                    const auto next = received % 127 + 1;
                    if (serial == 0 && kind == Kind::Ready && (packet.data & (1u << 22)) && !(packet.data >> 23)) {
                        deliver(kind, static_cast<unsigned>(packet.data));
                        continue;
                    }
                    if (serial == received || serial == next) Raw(Kind::Ack, serial);
                    if (serial == next) {
                        received = serial;
                        deliver(kind, static_cast<unsigned>(packet.data & 0xfffffff));
                    }
                }
            }
            const auto now = Clock::now();
            if (!session || !peer) return;
            if (!pending.empty()) {
                if (pendingSince == Clock::time_point{}) pendingSince = now;
                if (now - pendingSince > 90s) failed = true;
            }
            if (!pending.empty() && now >= retry && api->ready(channel)) {
                const auto& out = pending.front();
                const SkyBridge::Message packetOut{static_cast<unsigned>(out.kind) & 15, session,
                    (std::uint64_t{out.serial} << 28) | out.value};
                const SkyBridge::SendOptions options{SkyBridge::Priority::Critical, peer};
                if (api->send(channel, &packetOut, &options) == SkyBridge::SendResult::Queued) retry = now + 1100ms;
            }
            if (now >= nextHeartbeat && api->ready(channel) && Raw(Kind::Heartbeat, token)) nextHeartbeat = now + 3s;
        }
    };
}

