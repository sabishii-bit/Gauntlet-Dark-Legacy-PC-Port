#include <algorithm>
#include <cmath>
#include <exception>
#include <format>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"
#include "engine/ui/Canvas.h"
#include "engine/ui/SystemFont.h"

#include "game/app/OnlineRun.h"
#include "game/app/OnlineRunImpl.h"
#include "game/characters/ClassData.h"
#include "game/netplay/RollbackExchange.h"
#include "game/party/PartyNames.h"
namespace gdl::game {
std::optional<std::string> OnlineRun::stallNotice(f64 stalledSeconds, std::string_view pattern) {
    if (stalledSeconds < kStallNoticeSeconds) {
        return std::nullopt;
    }
    const auto left =
        static_cast<s32>(std::ceil(std::max(kStallDeadlineSeconds - stalledSeconds, 0.0)));
    try {
        return std::vformat(pattern, std::make_format_args(left));
    } catch (const std::format_error&) {
        return std::string(pattern);
    }
}
std::string OnlineRun::networkSummary(s32 pingMs) {
    return PeerLinkPanel::figure(pingMs);
}
std::vector<PeerLinkPanel::Row>
OnlineRun::linkRows(std::span<const LinkPeer> peers,
                    std::span<const std::optional<CharacterProfile>> party) {
    std::vector<std::pair<u8, PeerLinkPanel::Row>> seated;
    for (const auto& peer : peers) {
        if (peer.dropped) {
            continue;
        }

        s32 pingMs = -1;
        if (!peer.quiet && peer.pingMs) {
            pingMs = *peer.pingMs;
        } else if (!peer.quiet && peer.originAgeUs) {

            const u64 age = std::min(*peer.originAgeUs, RollbackExchange::kMaxProgressAgeUs);
            pingMs = static_cast<s32>((2 * age + 500) / 1000);
        }
        for (const u8 seat : peer.seats) {
            if (seat < party.size() && party[seat]) {
                const auto& profile = *party[seat];
                seated.emplace_back(seat, PeerLinkPanel::Row{PartyNames::shownName(profile.name),
                                                             playerColor(profile.color), pingMs});
            }
        }
    }
    std::ranges::sort(seated, {}, &std::pair<u8, PeerLinkPanel::Row>::first);
    std::vector<PeerLinkPanel::Row> rows;
    rows.reserve(seated.size());
    for (auto& [seat, row] : seated) {
        rows.push_back(std::move(row));
    }
    return rows;
}
void OnlineRun::status(RenderDevice& device, std::string message) {
    if (message == m_status) {
        return;
    }
    m_status = std::move(message);
    log::info("Online run: {}", m_status);
    if (m_status.empty()) {
        m_statusTexture.reset();
        return;
    }
    try {
        const auto image = rasterizeSystemText(m_status, 32);
        m_statusTexture = device.createTexture(
            {image.width, image.height, TextureFilter::Linear, TextureWrap::ClampToEdge},
            image.pixels);
    } catch (const std::exception& error) {
        m_statusTexture.reset();
        log::warn("Online status: {}", error.what());
    }
}
void OnlineRun::render(RenderDevice& device, const Mat4& projection, f32 width, f32 height,
                       f64 seconds, f32 frameBlend) {
    renderScene(device, projection, width, height, seconds, frameBlend);
    renderNotices(device, projection, width, height);
}
void OnlineRun::renderScene(RenderDevice& device, const Mat4& projection, f32 width, f32 height,
                            f64 seconds, f32 frameBlend) {
#if GDL_ENABLE_NETPLAY
    if (m_impl) {
        m_impl->nativePlay.render(device, projection, width, height, seconds, frameBlend);
    }
#else
    (void)device;
    (void)projection;
    (void)width;
    (void)height;
    (void)seconds;
    (void)frameBlend;
#endif
}
void OnlineRun::renderNotices(RenderDevice& device, const Mat4& projection, f32 width,
                              f32 height) const {
#if GDL_ENABLE_NETPLAY
    if (m_impl && m_impl->nativePlay.entryVisible()) {
        return;
    }
#endif
    if (m_statusTexture != nullptr) {
        Canvas canvas;
        canvas.begin(device, projection, {.depthWrite = false, .depthTest = false, .fog = {}});
        const f32 textWidth = std::min(width - 16, static_cast<f32>(m_statusTexture->width()) / 2);
        const f32 textHeight = textWidth * static_cast<f32>(m_statusTexture->height()) /
                               static_cast<f32>(m_statusTexture->width());
        canvas.fill({4, height - textHeight - 12, width - 8, textHeight + 8},
                    Color::rgba(0, 0, 0, 220));
        canvas.draw(*m_statusTexture, {8, height - textHeight - 8, textWidth, textHeight});
        canvas.end();
    }
}
bool OnlineRun::linksShown() const {
#if GDL_ENABLE_NETPLAY
    return m_impl && !m_impl->nativePlay.entryVisible() && !m_links.rows().empty();
#else
    return false;
#endif
}
void OnlineRun::renderLinks(RenderDevice& device, Extent2D extent) const {
    if (linksShown()) {
        m_links.render(device, extent);
    }
}
f32 OnlineRun::linksInset() const {
    return linksShown() ? m_links.inset() : 0;
}
}
