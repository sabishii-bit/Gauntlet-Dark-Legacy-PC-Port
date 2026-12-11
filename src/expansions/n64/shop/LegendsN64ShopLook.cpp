#include "expansions/n64/shop/LegendsN64ShopLook.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/core/Error.h"
#include "engine/io/AssetLocator.h"
#include "engine/io/File.h"
#include "engine/ui/Canvas.h"

#include "expansions/n64/formats/LegendsN64Font.h"
#include "expansions/n64/formats/LegendsN64Texture.h"
#include "expansions/n64/hud/LegendsN64Frame.h"
#include "expansions/n64/hud/LegendsN64HudIcons.h"
#include "expansions/n64/hud/LegendsN64HudLayout.h"
#include "expansions/n64/hud/LegendsN64HudPainter.h"
#include "expansions/n64/hud/LegendsN64HudText.h"
#include "expansions/shared/hud/LegendsHudStyleIds.h"
#include "expansions/shared/shop/LegendsTally.h"
#include "game/characters/Progression.h"
#include "game/shop/InventoryPanel.h"
#include "game/shop/ShopPurchase.h"

namespace gdl::game {

namespace {

/** The screens' colours, from their RGBA5551 words: f83f, fe01, fb11, a53f, 0181, 003f, and
 * the white of ffff. */
constexpr Color kMagenta = Color::rgba(248, 0, 248);
constexpr Color kGold = Color::rgba(248, 192, 0);
constexpr Color kKills = Color::rgba(248, 96, 64);
constexpr Color kExperience = Color::rgba(160, 160, 248);
constexpr Color kGreen = Color::rgba(0, 48, 0);
constexpr Color kBlue = Color::rgba(0, 0, 248);
constexpr Color kWhite = Color::rgba(248, 248, 248);
/** The tally's running line runs from white to these (e0814a58 to e0814a94). */
constexpr std::array<Color, 3> kRunning{Color::rgba(255, 192, 0), Color::rgba(255, 96, 64),
                                        Color::rgba(160, 160, 255)};
constexpr std::array<Color, 3> kRowInk{kGold, kKills, kExperience};
/** The waiting panel's glow colours by costume colour, the prim and env pair FUN_e0814240
 * gives (jump table e081c780): the prim opaque, the env clear. */
constexpr std::array<Color, 4> kGlowPrim{Color::rgba(255, 255, 64), Color::rgba(64, 64, 255),
                                         Color::rgba(255, 64, 64), Color::rgba(64, 255, 64)};
constexpr std::array<Color, 4> kGlowEnv{Color::rgba(255, 255, 0, 0), Color::rgba(0, 0, 255, 0),
                                        Color::rgba(255, 0, 0, 0), Color::rgba(0, 255, 0, 0)};
constexpr std::string_view kGlow = "FACE_GLOW";
/** The waiting panel's glow and portrait stand at (3, 13) of the panel (e080a3b4). */
constexpr f32 kWaitingX = 3;
constexpr f32 kWaitingY = 13;
/** The N64's words by their native ids: Gold, Kills, Exp. */
constexpr std::array<s32, 3> kTallyWords{149, 150, 147};
constexpr s32 kYouWord = 248;
constexpr s32 kLiveWord = 249;
constexpr s32 kExitWord = 385;
constexpr s32 kShopWord = 430;
constexpr s32 kYouHaveWord = 191;
constexpr s32 kNoneWord = 195;
constexpr s32 kNoWord = 196;
constexpr s32 kItemWord = 186;
constexpr s32 kItemsWord = 187;
constexpr s32 kPointWord = 188;
constexpr s32 kPointsWord = 189;
constexpr s32 kWaitingWord = 235;
constexpr s32 kSaveAndReturnWord = 387; ///< "Save and Return" on two lines (0x183, e080772c)
constexpr s32 kLevelWord = 145;
/** Strength, Armour, Magic, Speed, Max Hlth, in the order Dark Legacy's stats page lists. */
constexpr std::array<s32, 5> kStatWords{141, 143, 144, 142, 140};
constexpr std::array<std::string_view, 3> kHeaps{"pile:GOLD", "pile:SKULL", "pile:EXP"};
constexpr std::array<std::string_view, 3> kHeapCaps{"pile:GOLD_TOP", "pile:SKULL_TOP",
                                                    "pile:EXP_TOP"};
constexpr u8 kRestingArrow = 0x60; ///< the C arrows at rest (FUN_e0812b8c)
constexpr u8 kDimmed = 0x80;       ///< an arrow or icon that can do nothing now
constexpr u8 kNameBox = 0xb0;      ///< the white box behind an item's name
constexpr u8 kFiveBits = 0xf8;     ///< a channel's bits an RGBA5551 word keeps
constexpr f32 kIconSize = 28; ///< a picture borrowed from Dark Legacy is fitted into this square

/** `words` in capitals: fonts 2 and 5 write small letters as capitals (FUN_e0016d48). */
std::string capitals(std::string_view words) {
    std::string upper{words};
    std::ranges::transform(upper, upper.begin(), [](unsigned char letter) {
        return static_cast<char>(letter >= 'a' && letter <= 'z' ? letter - 'a' + 'A' : letter);
    });
    return upper;
}

Color faded(Color color, u8 transparency) {
    return color.withAlpha(static_cast<u8>(255 - transparency));
}

std::optional<s32> seatOf(const ShopLane& lane) {
    const s32 seat = lane.member.player;
    return seat >= 0 && seat < 4 ? std::optional{seat} : std::nullopt;
}

/** A costume colour as the N64's tables index them: yellow, blue, red, green. */
s32 colourOf(const ShopLane& lane) {
    return std::clamp(lane.member.save.color, 0, 3);
}

/** The tally's three counts as the N64 shows them, in Dark Legacy's time. */
LegendsTallyLines tallyLines(const LevelTally& tally) {
    return legendsTallyLines(tally, LegendsN64ShopLook::tallyWeights(tally.results().totals));
}

/** The shop set's own picture for a Dark Legacy shop row's kind, where it has one. */
std::string_view shopIcon(s32 type) {
    switch (type) {
    case ShopItem::kKey: return "shop:KEY";
    case ShopItem::kPotion: return "shop:POTIONG_B";
    case ShopItem::kHealthRefill: return "shop:HEALTH";
    case 5: return "shop:STRENGTH";
    case 6: return "shop:SPEED";
    case 7: return "shop:ARMOR";
    case 8: return "shop:MAGIC";
    default: return {};
    }
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ') {
        text.remove_suffix(1);
    }
    return text;
}

/** The lines of `text` broken at `mark`, each trimmed, the empty ones left out. */
std::vector<std::string> linesOf(std::string_view text, char mark) {
    std::vector<std::string> lines;
    for (std::string_view rest = text; !rest.empty();) {
        const auto end = rest.find(mark);
        if (const std::string_view line = trimmed(rest.substr(0, end)); !line.empty()) {
            lines.emplace_back(line);
        }
        if (end == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(end + 1);
    }
    return lines;
}

/** `lines` joined by a space, or by none beside a hyphen at a line's end. */
std::string joined(std::span<const std::string> lines) {
    std::string line;
    for (const std::string& part : lines) {
        if (!line.empty() && line.back() != '-' && part.front() != '-') {
            line += ' ';
        }
        line += part;
    }
    return line;
}

/** A frame placing what is drawn at (0, 0) at (left, top), scaled. */
Mat4 placed(f32 left, f32 top, f32 scaleX, f32 scaleY) {
    return glm::scale(glm::translate(Mat4{1.0f}, Vec3{left, top, 0.0f}),
                      Vec3{scaleX, scaleY, 1.0f});
}

bool lit(const std::optional<f64>& at, f64 seconds) {
    return at && (seconds - *at) * 30.0 < static_cast<f64>(LegendsN64ShopLook::kFlashTicks);
}

} // namespace

std::string_view LegendsN64ShopLook::id() const {
    return kLegendsN64HudStyle;
}

u8 LegendsN64ShopLook::borderTransparency(s64 step, s32 seat, s32 column, s32 row) {
    const s64 turned = step - s64{2} * seat - column + s64{2} * row;
    const s64 phase = ((turned % kPulseSteps) + kPulseSteps) % kPulseSteps;
    const s64 transparency = phase < kPulseFlash ? std::abs(4 - phase) << 5 : s64{0x80};
    return static_cast<u8>(transparency & 0xe0);
}

s32 LegendsN64ShopLook::meterRise(s32 value, s32 reach) {
    return std::clamp(value, 0, 255) * reach / 255;
}

std::array<s32, 3> LegendsN64ShopLook::meterTargets(const std::array<s32, 3>& totals) {
    std::array<s32, 3> targets{};
    for (usize heap = 0; heap < targets.size(); ++heap) {
        const f32 part = static_cast<f32>(std::max(totals[heap], 0)) /
                         static_cast<f32>(kMeterMaxima[heap]) * 255.0f;
        targets[heap] = static_cast<s32>(std::min(part, 255.0f));
    }
    return targets;
}

std::array<f32, 3> LegendsN64ShopLook::tallyWeights(const std::array<s32, 3>& totals) {
    std::array<f32, 3> weights{};
    const auto targets = meterTargets(totals);
    for (usize heap = 0; heap < weights.size(); ++heap) {
        weights[heap] =
            static_cast<f32>(std::max((targets[heap] + kMeterStep - 1) / kMeterStep, 1));
    }
    return weights;
}

s32 LegendsN64ShopLook::meterValue(s32 target, f32 fraction) {
    const f32 reached = static_cast<f32>(target) * std::clamp(fraction, 0.0f, 1.0f);
    const auto steps = static_cast<s32>(std::ceil(reached / static_cast<f32>(kMeterStep)));
    return std::min(steps * kMeterStep, 255);
}

std::string LegendsN64ShopLook::nameLine(std::string_view description) {
    return capitals(joined(linesOf(description, '\n')));
}

f32 LegendsN64ShopLook::nameScale(s32 width) {
    if (width <= kNameWidth) {
        return 1.0f;
    }
    const f32 room = static_cast<f32>(kNameWidth) / static_cast<f32>(width);
    const f32 steps = std::floor((room - kLeastNameScale) * static_cast<f32>(kNameScaleSteps));
    return kLeastNameScale + steps / static_cast<f32>(kNameScaleSteps);
}

LegendsN64ShopLook::NameFit LegendsN64ShopLook::fitName(std::string_view description,
                                                        const Measure& measure) {
    std::vector<std::string> lines = linesOf(description, '\n');
    for (std::string& line : lines) {
        line = capitals(line);
    }
    const std::string one = joined(lines);
    if (const f32 scale = nameScale(measure(one)); scale >= kLeastNameScale) {
        return {.lines = {one}, .scaleX = scale, .scaleY = scale};
    }
    // Two lines at half size: Dark Legacy's own, else halves at a space, split where the wider
    // of the two is narrowest.
    std::vector<std::pair<std::string, std::string>> splits;
    for (usize at = 1; at < lines.size(); ++at) {
        splits.emplace_back(joined(std::span{lines}.first(at)),
                            joined(std::span{lines}.subspan(at)));
    }
    if (splits.empty()) {
        for (usize at = one.find(' '); at != std::string::npos; at = one.find(' ', at + 1)) {
            splits.emplace_back(one.substr(0, at), one.substr(at + 1));
        }
    }
    NameFit fit{.lines = {one}, .scaleX = kLeastNameScale, .scaleY = kLeastNameScale};
    s32 widest = measure(one);
    for (const auto& [first, second] : splits) {
        const s32 wider = std::max(measure(first), measure(second));
        if (wider < widest || fit.lines.size() == 1) {
            widest = wider;
            fit.lines = {first, second};
        }
    }
    // A line wider still is squeezed across to the room.
    const f32 room = static_cast<f32>(kNameWidth) / static_cast<f32>(std::max(widest, 1));
    fit.scaleX = std::min(kLeastNameScale, room);
    return fit;
}

s32 LegendsN64ShopLook::centredLeft(s32 anchor, f32 width) {
    // FUN_e080e350 truncates half the width plus a half: for a width never below none, rounding.
    return anchor - static_cast<s32>(std::lround(std::max(width, 0.0f) * 0.5f));
}

Color LegendsN64ShopLook::fiveBit(Color color) {
    return Color::rgba(color.r & kFiveBits, color.g & kFiveBits, color.b & kFiveBits, color.a);
}

Color LegendsN64ShopLook::runningInk(usize heap, s32 total, s32 counted) {
    const Color target = kRunning.at(heap);
    if (total <= 0) {
        return fiveBit(target);
    }
    const s64 left = std::max<s64>(total - counted, 0);
    const s64 done = std::min<s64>(counted, total);
    const auto blend = [&](u8 to) {
        return static_cast<u8>((left * 255 + s64{to} * done) / total);
    };
    return fiveBit(Color::rgba(blend(target.r), blend(target.g), blend(target.b)));
}

std::vector<u8> LegendsN64ShopLook::glowPixels(std::span<const u8> intensity, s32 colour) {
    const auto at =
        static_cast<usize>(std::clamp(colour, 0, static_cast<s32>(kGlowPrim.size()) - 1));
    const Color prim = kGlowPrim.at(at);
    const Color env = kGlowEnv.at(at);
    const auto mix = [](u8 from, u8 to, u8 amount) {
        return static_cast<u8>(from + ((to - from) * amount + 127) / 255);
    };
    std::vector<u8> pixels(intensity.size());
    for (usize texel = 0; texel + 3 < intensity.size(); texel += 4) {
        const u8 amount = intensity[texel];
        pixels[texel] = mix(env.r, prim.r, amount);
        pixels[texel + 1] = mix(env.g, prim.g, amount);
        pixels[texel + 2] = mix(env.b, prim.b, amount);
        pixels[texel + 3] = static_cast<u8>(prim.a * amount / 255);
    }
    return pixels;
}

u8 LegendsN64ShopLook::rowTransparency(s32 total, s32 counted, bool counting) {
    if (!counting || total <= 0) {
        return 0;
    }
    return static_cast<u8>(std::clamp(total - counted, 0, total) * 255 / total);
}

void LegendsN64ShopLook::loadBank(RenderDevice& device, const std::filesystem::path& file,
                                  std::string_view bank, std::string_view prefix) {
    std::vector<formats::LegendsN64Texture> pictures;
    try {
        pictures = formats::decodeLegendsN64Textures(readFile(file));
    } catch (const std::exception& error) {
        throw FormatError(std::format("{}: {}", bank, error.what()));
    }
    for (formats::LegendsN64Texture& picture : pictures) {
        if (!picture.external && !picture.image.pixels.empty() && !picture.name.empty()) {
            const std::string name = capitals(picture.name);
            if (prefix == "hud" && name == "COLORI") {
                makeLegendsN64BackgroundOpaque(picture.image.pixels);
            }
            m_art.add(std::format("{}:{}", prefix, name),
                      uploadHudTexture(device, picture.image.width, picture.image.height,
                                       picture.image.pixels));
            if (prefix == "pile" && name == kGlow) {
                // The blitter mixes the glow's colours by its intensity: one picture a colour.
                for (s32 colour = 0; colour < static_cast<s32>(kGlowPrim.size()); ++colour) {
                    m_art.add(std::format("pile:{}_{}", kGlow, colour),
                              uploadHudTexture(device, picture.image.width, picture.image.height,
                                               glowPixels(picture.image.pixels, colour)));
                }
            }
        }
    }
}

void LegendsN64ShopLook::loadFont(RenderDevice& device, const std::filesystem::path& file,
                                  std::string_view name, Font& font) {
    formats::LegendsN64Font decoded;
    try {
        decoded = formats::LegendsN64Font::parse(readFile(file));
    } catch (const std::exception& error) {
        throw FormatError(std::format("{}: {}", name, error.what()));
    }
    font.glyphs = std::move(decoded.font);
    font.sheet =
        uploadHudTexture(device, decoded.atlas.width, decoded.atlas.height, decoded.atlas.pixels);
    font.text.setFont(&font.glyphs, font.sheet.get());
}

bool LegendsN64ShopLook::load(RenderDevice& device, const std::filesystem::path& root,
                              DarkLegacyShopArt& /*darkLegacy*/,
                              std::span<const PartyMember> /*party*/) {
    const AssetLocator files{root};
    std::array<std::filesystem::path, kRequiredFiles.size()> found;
    for (usize i = 0; i < kRequiredFiles.size(); ++i) {
        const auto file = files.find(kRequiredFiles[i]);
        if (!file) {
            return false;
        }
        found[i] = *file;
    }
    loadBank(device, found[0], kColumnBank, "column");
    loadBank(device, found[1], kPileBank, "pile");
    loadBank(device, found[2], kShopBank, "shop");
    loadBank(device, found[3], kHudBank, "hud");
    loadFont(device, found[4], kSmallFontFile, m_small);
    loadFont(device, found[5], kNameFontFile, m_name);
    loadFont(device, found[6], kTitleFontFile, m_title);
    for (const std::string_view name :
         {"column:TOWER1",  "column:TOWER2", "column:TOWER3",  "column:TOWER4", "column:HBTOP",
          "column:HBEDGE",  "column:HBBOT",  "pile:GOLD",      "pile:GOLD_TOP", "pile:SKULL",
          "pile:SKULL_TOP", "pile:EXP",      "pile:EXP_TOP",   "shop:BUY_OFF",  "shop:BUY_ON",
          "shop:SELL_OFF",  "shop:SELL_ON",  "hud:TEXTSCROLL", "hud:COLORI",    "hud:BORDER"}) {
        if (art(name) == nullptr) {
            throw FormatError(std::format("the N64 extraction has no {}", name));
        }
    }
    // The name box is as tall as the font's H, less a row, and a row over and under it.
    const BitmapGlyph* const letter = m_small.glyphs.glyph('H');
    m_nameRows = letter != nullptr && letter->rows > 0 ? letter->rows : m_small.glyphs.height();
    return true;
}

Rect LegendsN64ShopLook::laneArea(s32 seat) const {
    const auto x = static_cast<f32>(std::clamp(seat, 0, 3) * kPanelWidth);
    const Vec2 corner = LegendsN64Frame::toCanvas({x, 0});
    const Vec2 far =
        LegendsN64Frame::toCanvas({x + static_cast<f32>(kPanelWidth), LegendsN64Frame::kHeight});
    return {corner.x, corner.y, far.x - corner.x, far.y - corner.y};
}

void LegendsN64ShopLook::control(ShopLookFrame& frame, const ShopLane& lane, const Rect& area,
                                 ShopPointerAction action, usize row) const {
    // What the mouse presses is laid out on the canvas, where the frame's units fall.
    const Vec2 corner = LegendsN64Frame::toCanvas({area.x, area.y});
    const Vec2 far = LegendsN64Frame::toCanvas({area.x + area.width, area.y + area.height});
    frame.controls.add(Rect{corner.x, corner.y, far.x - corner.x, far.y - corner.y},
                       {lane.member.player, lane.phase, action, row}, laneArea(lane.member.player));
}

void LegendsN64ShopLook::picture(ShopLookFrame& frame, std::string_view name, f32 x, f32 y,
                                 u8 transparency, bool mirrored) const {
    if (const Texture* const pixels = art(name)) {
        frame.canvas.draw(
            *pixels,
            Rect{x, y, static_cast<f32>(pixels->width()), static_cast<f32>(pixels->height())},
            mirrored ? Rect{1, 0, -1, 1} : Rect{0, 0, 1, 1}, faded(Color::white(), transparency));
    }
}

void LegendsN64ShopLook::drawBorder(ShopLookFrame& frame, s32 seat, s64 step) const {
    // HBTOP, HBEDGE and HBBOT down the left, and mirrored down the right (screen 0x28's rows
    // e080c540 to e080c6d0).
    const auto x = static_cast<f32>(seat * kPanelWidth);
    constexpr std::array<std::string_view, 3> kPieces{"column:HBTOP", "column:HBEDGE",
                                                      "column:HBBOT"};
    constexpr std::array<f32, 3> kPieceY{0, 31, 139};
    constexpr std::array<f32, 3> kRightX{52, 101, 52};
    for (s32 row = 0; row < 3; ++row) {
        const auto piece = static_cast<usize>(row);
        picture(frame, kPieces[piece], x, kPieceY[piece], borderTransparency(step, seat, 0, row));
        picture(frame, kPieces[piece], x + kRightX[piece], kPieceY[piece],
                borderTransparency(step, seat, 1, row), true);
    }
}

void LegendsN64ShopLook::drawStrip(ShopLookFrame& frame,
                                   const std::array<const ShopLane*, 4>& seated) const {
    // game.bin's HUD under the panels (FUN_e0056630, FUN_e0057b90): its tally and shop states
    // set every seat's panel to the empty one (FUN_e0059144), in the costume's dark shade, or a
    // seat nobody plays in its own.
    for (usize seat = 0; seat < seated.size(); ++seat) {
        const s32 colour =
            seated[seat] != nullptr ? colourOf(*seated[seat]) : static_cast<s32>(seat);
        drawLegendsN64EmptyPanel(frame.canvas, art("hud:COLORI"), art("hud:BORDER"),
                                 static_cast<f32>(LegendsN64HudLayout::kSlotX.at(seat)),
                                 LegendsN64HudLayout::kDark.at(static_cast<usize>(colour)));
    }
}

void LegendsN64ShopLook::drawParchment(ShopLookFrame& frame, s32 seat) const {
    // TEXTSCROLL's top eight rows, its middle stretched and its last eight, 107 across from
    // one left of the panel (FUN_e0812f28 to game.bin FUN_e0071a10).
    const Texture* const scroll = art("hud:TEXTSCROLL");
    if (scroll == nullptr) {
        return;
    }
    const auto x = static_cast<f32>(seat * kPanelWidth - 1);
    const auto rows = static_cast<f32>(scroll->height());
    const auto slice = [&](f32 y, f32 height, f32 from, f32 count) {
        frame.canvas.draw(*scroll, Rect{x, y, 107, height}, Rect{0, from / rows, 1, count / rows},
                          Color::white());
    };
    slice(30, 8, 0, 8);
    slice(38, 84, 8, 15);
    slice(122, 8, 23, 8);
}

void LegendsN64ShopLook::drawHeaps(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    const auto x = static_cast<f32>(*seat * kPanelWidth);
    const auto targets = meterTargets(lane.tally.results().totals);
    const LegendsTallyLines lines = tallyLines(lane.tally);
    for (usize heap = 0; heap < kHeaps.size(); ++heap) {
        const Texture* const body = art(kHeaps[heap]);
        const Texture* const cap = art(kHeapCaps[heap]);
        if (body == nullptr || cap == nullptr) {
            continue;
        }
        // The cap rises from row 154; the body's sixteen rows repeat under it down to the
        // panel's foot, hung from the cap so the pattern rises with it (FUN_e080f5dc).
        const s32 rise =
            meterRise(meterValue(targets[heap], lines[heap].fraction), kMeterReach[heap]);
        const s32 top = kMeterY - rise;
        frame.canvas.draw(*cap,
                          Rect{x, static_cast<f32>(top), static_cast<f32>(kPanelWidth),
                               static_cast<f32>(kMeterRows)},
                          Color::white());
        for (s32 y = top + kMeterRows; y < kPanelHeight; y += kMeterRows) {
            const s32 shown = std::min(kMeterRows, kPanelHeight - y);
            frame.canvas.draw(*body,
                              Rect{x, static_cast<f32>(y), static_cast<f32>(kPanelWidth),
                                   static_cast<f32>(shown)},
                              Rect{0, 0, 1, static_cast<f32>(shown) / kMeterRows}, Color::white());
        }
    }
}

void LegendsN64ShopLook::drawExit(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // The A button and "Exit" (e080c720): Dark Legacy's way on from a page.
    const s32 x = *seat * kPanelWidth;
    const std::string word = capitals(frame.darkLegacy.words(legendsN64HudTextKey(kExitWord)));
    picture(frame, "column:ABUTTON", static_cast<f32>(x + 25), 206);
    m_small.text.draw(frame.canvas, x + 47, 209, word, TextStyle{1.0f, kWhite});
    control(frame, lane,
            Rect{static_cast<f32>(x + 25), 206,
                 static_cast<f32>(22 + m_small.text.measure(word, 1.0f)), 12},
            ShopPointerAction::Continue);
}

void LegendsN64ShopLook::drawWayOut(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // A and "Save and Return" over the HUD strip (widget e080772c): the N64 leaves its shop
    // keeping what was bought, as Dark Legacy's EXIT does. Its second line starts a line's
    // height down (FUN_e00180e0).
    const s32 x = *seat * kPanelWidth;
    const std::vector<std::string> lines =
        linesOf(capitals(frame.darkLegacy.words(legendsN64HudTextKey(kSaveAndReturnWord))), '\n');
    picture(frame, "column:ABUTTON", static_cast<f32>(x + 10), 182);
    s32 widest = 0;
    s32 y = 185;
    for (const std::string& line : lines) {
        m_small.text.draw(frame.canvas, x + 32, y, line, TextStyle{1.0f, kWhite});
        widest = std::max(widest, m_small.text.measure(line, 1.0f));
        y += m_small.text.lineHeight(1.0f);
    }
    control(frame, lane,
            Rect{static_cast<f32>(x + 10), 182, static_cast<f32>(22 + widest),
                 static_cast<f32>(y - 182)},
            ShopPointerAction::Buy, lane.cursor);
}

void LegendsN64ShopLook::drawTally(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    const s32 x = *seat * kPanelWidth;
    const auto word = [&](s32 native) {
        return frame.darkLegacy.words(legendsN64HudTextKey(native));
    };
    const auto centred = [&](const Font& font, s32 y, std::string_view text, Color ink) {
        font.text.draw(frame.canvas,
                       centredLeft(x + 52, static_cast<f32>(font.text.measure(text, 1.0f))), y,
                       text, TextStyle{1.0f, ink});
    };
    centred(m_title, 9, word(kYouWord), kMagenta);
    centred(m_title, 25, word(kLiveWord), kMagenta);
    const LevelTally& tally = lane.tally;
    // Gold, then kills, then experience (FUN_e081509c). The line under them counts the heap
    // now rising, its ink running from white to the heap's own as it does (FUN_e0814a38); the
    // last heap's stays. Before the first step it reads its gold in gold (FUN_e0814e30).
    const LegendsTallyLines lines = tallyLines(tally);
    const usize running = legendsTallyRunning(lines);
    const s32 counted = lines[running].counted;
    const bool begun = legendsTallyProgress(tally) > 0;
    const Color ink = begun ? runningInk(running, tally.results().totals[running], counted)
                            : fiveBit(kRunning[running]);
    centred(m_name, 41, std::format("{} {:4}", capitals(word(kTallyWords[running])), counted), ink);
    // Under the panel each heap's figure and word, "   0" from the first, fading in as it
    // counts (e080c270 to e080c400).
    for (usize heap = 0; heap < kTallyWords.size(); ++heap) {
        const s32 total = tally.results().totals[heap];
        const s32 now = lines[heap].counted;
        const TextStyle style{
            1.0f, faded(kRowInk[heap], rowTransparency(total, now, begun && lines[heap].started))};
        const s32 y = 179 + static_cast<s32>(heap) * 9;
        const std::string figure = std::format("{:4}", now);
        m_small.text.draw(frame.canvas, x + 49 - m_small.text.measure(figure, 1.0f), y, figure,
                          style);
        m_small.text.draw(frame.canvas, x + 54, y, capitals(word(kTallyWords[heap])), style);
    }
    // A and Exit stand from the first frame; Dark Legacy's first press ends the count.
    drawExit(frame, lane);
}

void LegendsN64ShopLook::drawName(ShopLookFrame& frame, s32 x, const ShopItem& item) const {
    // The item's name in blue on a white box a pixel larger all round (FUN_e0812bc8), shrunk to
    // the widest name the N64 letters.
    const NameFit fit = fitName(
        item.description, [&](std::string_view line) { return m_small.text.measure(line, 1.0f); });
    f32 widest = 0;
    for (const std::string& line : fit.lines) {
        widest = std::max(widest, static_cast<f32>(m_small.text.measure(line, 1.0f)) * fit.scaleX);
    }
    if (const Texture* const box = art("shop:WHITEBACK")) {
        frame.canvas.draw(*box,
                          Rect{static_cast<f32>(centredLeft(x + 54, widest) - 1), 42,
                               std::round(widest) + 2,
                               static_cast<f32>(m_nameRows - 1 + kNameBoxMargin)},
                          faded(Color::white(), kNameBox));
    }
    f32 top = 43;
    for (const std::string& line : fit.lines) {
        const f32 width = static_cast<f32>(m_small.text.measure(line, 1.0f)) * fit.scaleX;
        const s32 left = centredLeft(x + 54, width);
        if (fit.scaleX == 1.0f && fit.scaleY == 1.0f) {
            m_small.text.draw(frame.canvas, left, static_cast<s32>(top), line,
                              TextStyle{1.0f, kBlue});
        } else {
            const CanvasFrame scaled(frame.canvas,
                                     placed(static_cast<f32>(left), top, fit.scaleX, fit.scaleY));
            m_small.text.draw(frame.canvas, 0, 0, line, TextStyle{1.0f, kBlue});
        }
        top += static_cast<f32>(m_nameRows) * fit.scaleY;
    }
}

void LegendsN64ShopLook::drawShop(ShopLookFrame& frame, const ShopLookView& view,
                                  const ShopLane& lane, const Lane& state, bool lettering) const {
    const auto seat = seatOf(lane);
    const auto& items = view.session.catalog().items();
    if (!seat || lane.cursor >= items.size()) {
        return;
    }
    const s32 x = *seat * kPanelWidth;
    const auto left = static_cast<f32>(x);
    const ShopItem& item = items[lane.cursor];
    const auto& save = lane.member.save;
    const bool wayOut = item.type == ShopItem::kExit || item.price <= 0;
    const bool owned = !wayOut && ownsShopItem(save, item);
    const bool canBuy = !wayOut && shopEligibility(save, lane.stats, item) == ShopResult::Bought;
    const auto word = [&](s32 native) {
        return frame.darkLegacy.words(legendsN64HudTextKey(native));
    };
    if (!lettering) {
        // The arrows: a C arrow is lit for seven thirtieths after its press moves the list, and
        // the Buy or Sell arrow after it trades; one that can do nothing now is dimmed. An arrow
        // the mouse rests on is lit as a press would light it: a trade's only where one would be
        // made.
        const auto hovered = [&](ShopPointerAction action) {
            const auto& resting = view.hovered[static_cast<usize>(*seat)];
            return resting && resting->seat == lane.member.player && resting->phase == lane.phase &&
                   resting->action == action &&
                   (action == ShopPointerAction::Previous || action == ShopPointerAction::Next ||
                    resting->row == lane.cursor);
        };
        const bool moved = lit(state.movedAt, view.seconds);
        picture(frame, "column:CUBUTTON", left + 45, 32,
                (moved && state.moved < 0) || hovered(ShopPointerAction::Previous) ? u8{0}
                                                                                   : kRestingArrow);
        picture(frame, "column:CDBUTTON", left + 45, 118,
                (moved && state.moved > 0) || hovered(ShopPointerAction::Next) ? u8{0}
                                                                               : kRestingArrow);
        control(frame, lane, Rect{left + 45, 32, 15, 10}, ShopPointerAction::Previous);
        control(frame, lane, Rect{left + 45, 118, 15, 10}, ShopPointerAction::Next);
        const bool traded = lit(state.tradedAt, view.seconds);
        // A lit plate is a picture of its own, never dimmed: FUN_e081299c sets the transparency
        // of the unlit pictures alone, so the trade that left nothing more to trade still shows.
        if (wayOut) {
            // Nothing to trade on the way out: both plates dimmed, as the N64 shows an item
            // neither bought nor sold (FUN_e08128d8). A trade the cursor backed up here from
            // still lights its plate: FUN_e0812d2c lights it whatever is selected after.
            const bool sold = traded && state.traded == ShopResult::Sold;
            const bool bought = traded && state.traded == ShopResult::Bought;
            picture(frame, sold ? "shop:SELL_ON" : "shop:SELL_OFF", left + 3, 63,
                    sold ? u8{0} : kDimmed);
            picture(frame, bought ? "shop:BUY_ON" : "shop:BUY_OFF", left + 63, 63,
                    bought ? u8{0} : kDimmed);
            return;
        }
        const bool bought = (traded && state.traded == ShopResult::Bought) ||
                            (canBuy && hovered(ShopPointerAction::Buy));
        const bool sold = (traded && state.traded == ShopResult::Sold) ||
                          (owned && hovered(ShopPointerAction::Sell));
        picture(frame, sold ? "shop:SELL_ON" : "shop:SELL_OFF", left + 3, 63,
                sold || owned ? u8{0} : kDimmed);
        picture(frame, bought ? "shop:BUY_ON" : "shop:BUY_OFF", left + 63, 63,
                bought || canBuy ? u8{0} : kDimmed);
        // Both arrows answer the mouse on every item, dimmed or not, as right and left answer
        // the keys: a trade that cannot be made is refused with the N64's sound.
        control(frame, lane, Rect{left + 3, 63, 37, 44}, ShopPointerAction::Sell, lane.cursor);
        control(frame, lane, Rect{left + 63, 63, 37, 44}, ShopPointerAction::Buy, lane.cursor);
        // The shop set's own picture of the thing, else the HUD's icon of the powerup, each at
        // its own size (FUN_e081be38); else Dark Legacy's, fitted to the 28 square.
        const Color dim = faded(Color::white(), canBuy || owned ? u8{0} : kDimmed);
        const std::string_view own = shopIcon(item.type);
        const Texture* icon = own.empty() ? nullptr : art(own);
        if (icon == nullptr) {
            if (const auto powerup = shopPowerup(item)) {
                if (const auto name = legendsN64PowerupIcon(powerup->kind, powerup->flags)) {
                    icon = art(std::format("hud:{}", *name));
                }
            }
        }
        if (icon != nullptr) {
            frame.canvas.draw(*icon,
                              Rect{left + 38, 71, static_cast<f32>(icon->width()),
                                   static_cast<f32>(icon->height())},
                              dim);
        } else if (const Texture* const borrowed = frame.darkLegacy.art(item.texture)) {
            frame.canvas.draw(*borrowed, Rect{left + 38, 71, kIconSize, kIconSize}, dim);
        }
        return;
    }
    const std::string shop = capitals(word(kShopWord));
    m_name.text.draw(frame.canvas,
                     centredLeft(x + 52, static_cast<f32>(m_name.text.measure(shop, 1.0f))), 17,
                     shop, TextStyle{1.0f, kMagenta});
    drawName(frame, x, item);
    const auto right = [&](s32 edge, s32 y, std::string_view value, Color ink) {
        m_small.text.draw(frame.canvas, edge - m_small.text.measure(value, 1.0f), y, value,
                          TextStyle{1.0f, ink});
    };
    if (!wayOut) {
        // What one purchase gives, the prices over the arrows, and what the player has.
        const bool points = item.type == ShopItem::kHealthRefill;
        const s32 amount = std::max(item.amount, 1);
        const s32 unit = points ? (amount == 1 ? kPointWord : kPointsWord)
                                : (amount == 1 ? kItemWord : kItemsWord);
        right(x + 37, 53, std::format("{:3}", amount), kGreen);
        m_small.text.draw(frame.canvas, x + 42, 53, capitals(word(unit)), TextStyle{1.0f, kGreen});
        const std::string gold = capitals(word(kTallyWords[0]));
        m_small.text.draw(frame.canvas,
                          centredLeft(x + 52, static_cast<f32>(m_small.text.measure(gold, 1.0f))),
                          63, gold, TextStyle{1.0f, Color::black()});
        // What a sale would give, "   0" with none to sell (FUN_e08123c8); Dark Legacy's
        // three quarters of the price, not the N64's four fifths.
        if (sellableShopItem(item)) {
            right(x + 35, 66, std::format("{:4}", owned ? item.price * 3 / 4 : 0), kGreen);
        }
        right(x + 91, 66, std::format("{:4}", item.price), kGreen);
        const auto& inventory = save.progress().inventory;
        const auto stats = lane.statsValues(false); // strength, armor, magic, speed, health
        s32 held = owned ? 1 : 0;
        switch (item.type) {
        case ShopItem::kKey: held = inventory.keys; break;
        case ShopItem::kPotion: held = static_cast<s32>(inventory.potions.size()); break;
        case ShopItem::kHealthRefill: held = save.health(); break;
        case 5: held = stats[0]; break;
        case 6: held = stats[3]; break;
        case 7: held = stats[1]; break;
        case 8: held = stats[2]; break;
        default: break;
        }
        right(x + 62, 107, capitals(word(kYouHaveWord)), Color::black());
        m_small.text.draw(frame.canvas, x + 67, 107,
                          held > 0 ? std::to_string(held) : capitals(word(kNoneWord)),
                          TextStyle{1.0f, kGreen});
    } else {
        drawWayOut(frame, lane);
    }
    // The purse under the parchment: "n GOLD", or "NO GOLD" (e0806ffc, e08075ec).
    const std::string purse =
        save.gold > 0 ? std::format("{:6}", save.gold) : capitals(word(kNoWord));
    m_name.text.draw(frame.canvas, x + 58 - m_name.text.measure(purse, 1.0f), 133, purse,
                     TextStyle{1.0f, kGold});
    m_name.text.draw(frame.canvas, x + 60, 133, capitals(word(kTallyWords[0])),
                     TextStyle{1.0f, kGold});
}

void LegendsN64ShopLook::drawStats(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // The N64 has no page of a character's growth: Dark Legacy's is lettered on the
    // parchment in the shop's inks, with the N64's own words for the stats.
    const s32 x = *seat * kPanelWidth;
    const auto word = [&](s32 native) {
        return capitals(frame.darkLegacy.words(legendsN64HudTextKey(native)));
    };
    const std::string level =
        std::format("{} {}", word(kLevelWord), experienceLevel(lane.member.save.experience()));
    m_name.text.draw(frame.canvas,
                     centredLeft(x + 52, static_cast<f32>(m_name.text.measure(level, 1.0f))), 17,
                     level, TextStyle{1.0f, kMagenta});
    const auto before = lane.statsValues(true);
    const auto after = lane.statsValues(false);
    const auto reveal = lane.statsRevealTicks();
    const f64 ticks = lane.phaseSeconds * 60;
    const bool promotion = lane.phase == ShopPhase::BeforeStats;
    for (usize i = 0; i < kStatWords.size(); ++i) {
        const bool revealed = ticks > reveal[i] && (i < 4 || promotion);
        const Color ink = before[i] != after[i] && revealed ? kBlue : kGreen;
        const s32 y = 46 + static_cast<s32>(i) * 12;
        const std::string figure = std::to_string(revealed ? after[i] : before[i]);
        m_small.text.draw(frame.canvas, x + 10, y, word(kStatWords[i]), TextStyle{1.0f, ink});
        m_small.text.draw(frame.canvas, x + 94 - m_small.text.measure(figure, 1.0f), y, figure,
                          TextStyle{1.0f, ink});
    }
    if (lane.statsReady()) {
        drawExit(frame, lane);
    }
}

void LegendsN64ShopLook::drawWaiting(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // face_glow in the costume's colour (FUN_e0814324), then the class's portrait over it
    // (FUN_e0814564); a class the N64 has no portrait of shows the glow alone.
    const f32 x = static_cast<f32>(*seat * kPanelWidth) + kWaitingX;
    const s32 colour = colourOf(lane);
    if (const Texture* const glow = art(std::format("pile:{}_{}", kGlow, colour))) {
        frame.canvas.draw(
            *glow,
            Rect{x, kWaitingY, static_cast<f32>(glow->width()), static_cast<f32>(glow->height())},
            Color::white());
    }
    if (const auto portrait = legendsN64WaitingPortrait(lane.member.save.character, colour)) {
        picture(frame, std::format("pile:{}", *portrait), x, kWaitingY);
    }
}

void LegendsN64ShopLook::drawInventory(ShopLookFrame& frame, const ShopLane& lane) const {
    const auto seat = seatOf(lane);
    if (!seat) {
        return;
    }
    // Nor has the N64 a page of what a character carries: Dark Legacy's own, in the canvas's
    // units as Dark Legacy lays it out, its lane narrowed to the panel's.
    const Rect area = laneArea(*seat);
    const auto x = static_cast<s32>(area.x);
    const f32 squeeze = area.width / static_cast<f32>(InventoryPanel::kLaneWidth);
    const CanvasFrame narrowed(frame.canvas,
                               placed(area.x, 0, squeeze, 1.0f) *
                                   glm::translate(Mat4{1.0f}, Vec3{static_cast<f32>(-x), 0, 0}));
    for (const InventoryPiece& piece : lane.inventory.pieces(x)) {
        const Texture* const pixels = frame.darkLegacy.art(piece.texture);
        if (pixels == nullptr) {
            continue;
        }
        const auto width = static_cast<s32>(static_cast<f32>(pixels->width()) * piece.size);
        const auto height = static_cast<s32>(static_cast<f32>(pixels->height()) * piece.size);
        frame.canvas.draw(*pixels,
                          Rect{static_cast<f32>(piece.x), static_cast<f32>(piece.y),
                               static_cast<f32>(width), static_cast<f32>(height)},
                          Color::white().withAlpha(piece.opacity));
    }
    const TextPainter& lettering = frame.darkLegacy.lettering();
    for (const InventoryCount& count : lane.inventory.counts(x)) {
        const TextStyle style{count.scale, Color::white().withAlpha(count.opacity)};
        const std::string have = std::to_string(count.n);
        lettering.draw(frame.canvas, count.x - lettering.measure(have, count.scale), count.y, have,
                       style);
        lettering.draw(frame.canvas, count.x, count.y, std::format("/{}", count.m), style);
    }
}

void LegendsN64ShopLook::takeEvents(const ShopLookView& view) {
    for (const ShopEvent& event : view.events) {
        if (event.player < 0 || event.player >= static_cast<s32>(m_lanes.size())) {
            continue;
        }
        Lane& state = m_lanes[static_cast<usize>(event.player)];
        switch (event.cue) {
        case ShopCue::CursorNext:
        case ShopCue::CursorPrevious:
            state.moved = event.cue == ShopCue::CursorNext ? 1 : -1;
            state.movedAt = view.seconds;
            break;
        case ShopCue::Bought:
        case ShopCue::Sold:
            state.traded = event.cue == ShopCue::Bought ? ShopResult::Bought : ShopResult::Sold;
            state.tradedAt = view.seconds;
            break;
        default: break;
        }
    }
}

void LegendsN64ShopLook::draw(ShopLookFrame& frame, const ShopLookView& view) {
    const auto& lanes = view.session.lanes();
    std::array<const ShopLane*, 4> seated{};
    for (const ShopLane& lane : lanes) {
        if (const auto seat = seatOf(lane)) {
            seated[static_cast<usize>(*seat)] = &lane;
        }
    }
    takeEvents(view);
    const auto step = static_cast<s64>(view.seconds * kPulseStepsPerSecond);
    {
        // The N64's frame on the canvas: the HUD strip first, under all, then each panel's
        // pictures in the order its screen creates them (the tower, the heaps or the parchment
        // and what stands on it, the border), then its words over them all.
        const CanvasFrame native(frame.canvas, LegendsN64Frame::transform());
        drawStrip(frame, seated);
        for (s32 seat = 0; seat < 4; ++seat) {
            // A fallen player's panel is the empty one, as for a seat nobody plays (screen 0x16).
            const ShopLane* const found = seated[static_cast<usize>(seat)];
            const ShopLane* const lane =
                found != nullptr && !found->member.fallen ? found : nullptr;
            Lane& state = m_lanes[static_cast<usize>(seat)];
            picture(frame, std::format("column:TOWER{}", seat + 1),
                    static_cast<f32>(seat * kPanelWidth), 0);
            const ShopPhase phase = lane != nullptr ? lane->phase : ShopPhase::Done;
            if (phase != ShopPhase::Shopping) {
                state = {};
            }
            if (lane != nullptr) {
                switch (phase) {
                case ShopPhase::Tally: drawHeaps(frame, *lane); break;
                case ShopPhase::Shopping:
                    drawParchment(frame, seat);
                    drawShop(frame, view, *lane, state, false);
                    break;
                case ShopPhase::BeforeStats:
                case ShopPhase::AfterStats: drawParchment(frame, seat); break;
                case ShopPhase::Done: drawWaiting(frame, *lane); break;
                default: break;
                }
            }
            drawBorder(frame, seat, step);
            if (lane == nullptr) {
                continue;
            }
            switch (phase) {
            case ShopPhase::Tally: drawTally(frame, *lane); break;
            case ShopPhase::Shopping: drawShop(frame, view, *lane, state, true); break;
            case ShopPhase::BeforeStats:
            case ShopPhase::AfterStats: drawStats(frame, *lane); break;
            case ShopPhase::Inventory:
                if (lane->inventory.showsPrompt()) {
                    drawExit(frame, *lane);
                }
                break;
            case ShopPhase::Done: {
                // A seat done waits, as on the N64's own waiting panel (0xeb, e080a814).
                const std::string waiting =
                    capitals(frame.darkLegacy.words(legendsN64HudTextKey(kWaitingWord)));
                m_small.text.draw(
                    frame.canvas,
                    centredLeft(seat * kPanelWidth + 52,
                                static_cast<f32>(m_small.text.measure(waiting, 1.0f))),
                    185, waiting, TextStyle{1.0f, kWhite});
                break;
            }
            case ShopPhase::FinalStats: break;
            }
        }
    }
    for (const ShopLane& lane : lanes) {
        if (lane.phase == ShopPhase::Inventory) {
            drawInventory(frame, lane);
        }
    }
}

} // namespace gdl::game
