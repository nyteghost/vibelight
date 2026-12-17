#pragma once
#include <cstddef>
#include <string_view>

namespace vibelight {
enum class Ps5DiscoveryState { Unknown, Ready, Standby };

inline std::string_view trimDiscovery(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}
inline bool discoveryKeyEqual(std::string_view a, std::string_view b)
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        char c = a[i];
        if (c >= 'A' && c <= 'Z') c = char(c + ('a' - 'A'));
        if (c != b[i]) return false;
    }
    return true;
}

// Parse only the protocol version and readiness status; never trust or
// persist host-provided names, identities, addresses, credentials or ports.
inline Ps5DiscoveryState parsePs5Discovery(std::string_view packet)
{
    using State = Ps5DiscoveryState;
    if (packet.empty() || packet.size() > 2048) return State::Unknown;
    if (packet.back() == '\0') packet.remove_suffix(1);
    if (packet.find('\0') != std::string_view::npos) return State::Unknown;
    const auto end = packet.find('\n');
    if (end == std::string_view::npos) return State::Unknown;
    const auto status = trimDiscovery(packet.substr(0, end));
    if (status.size() < 12 || status.substr(0, 9) != "HTTP/1.1 " ||
        (status.size() > 12 && status[12] != ' ')) return State::Unknown;
    const auto code = status.substr(9, 3);
    if (code != "200" && code != "620") return State::Unknown;
    packet.remove_prefix(end + 1);
    bool version = false;
    while (!packet.empty()) {
        const auto next = packet.find('\n');
        const auto line = trimDiscovery(packet.substr(0, next));
        const auto colon = line.find(':');
        if (colon != std::string_view::npos &&
            discoveryKeyEqual(trimDiscovery(line.substr(0, colon)), "device-discovery-protocol-version")) {
            if (version || trimDiscovery(line.substr(colon + 1)) != "00030010") return State::Unknown;
            version = true;
        }
        if (next == std::string_view::npos) break;
        packet.remove_prefix(next + 1);
    }
    return !version ? State::Unknown : code == "200" ? State::Ready : State::Standby;
}
}
