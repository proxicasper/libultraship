#include "ship/window/gui/GameOverlay.h"

#include "ship/config/ConsoleVariable.h"
#include "ship/resource/File.h"
#include "ship/window/gui/resource/Font.h"
#include "ship/window/gui/resource/FontFactory.h"
#include "ship/resource/archive/Archive.h"
#include "ship/resource/ResourceManager.h"
#include "ship/Context.h"
#include "ship/window/Window.h"
#include "ship/window/gui/Gui.h"
#include "ship/utils/StringHelper.h"
#include <cstring>
#include <fstream>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <imgui_internal.h>

// A private copy of stb_truetype, only for reading kerning pairs (kern and GPOS tables).
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <imstb_truetype.h>

namespace Ship {
GameOverlay::GameOverlay() {
}

GameOverlay::~GameOverlay() {
    SPDLOG_TRACE("destruct game overlay");
}

void GameOverlay::LoadFont(const std::string& name, float fontSize, const ResourceIdentifier& identifier) {
    ImGuiIO& io = ImGui::GetIO();
    auto initData = std::make_shared<ResourceInitData>();
    initData->Format = RESOURCE_FORMAT_BINARY;
    initData->Type = static_cast<uint32_t>(RESOURCE_TYPE_FONT);
    initData->ResourceVersion = 0;
    initData->Path = identifier.Path;
    std::shared_ptr<Font> font = std::static_pointer_cast<Font>(
        Context::GetRawInstance()->GetResourceManager()->LoadResource(identifier, false, initData));

    if (font == nullptr) {
        SPDLOG_ERROR("Failed to load font: {}", name);
        return;
    }
    ImFontConfig fontConf = {};
    fontConf.FontDataOwnedByAtlas = false;
    mFonts[name] = io.Fonts->AddFontFromMemoryTTF(font->Data, font->DataSize, fontSize, &fontConf);
    RememberFontData(mFonts[name], font->Data, font->DataSize);
}

void GameOverlay::LoadFont(const std::string& name, float fontSize, const std::string& path) {
    ImGuiIO& io = ImGui::GetIO();
    auto initData = std::make_shared<ResourceInitData>();
    initData->Format = RESOURCE_FORMAT_BINARY;
    initData->Type = static_cast<uint32_t>(RESOURCE_TYPE_FONT);
    initData->ResourceVersion = 0;
    initData->Path = path;
    std::shared_ptr<Font> font = std::static_pointer_cast<Font>(
        Context::GetRawInstance()->GetResourceManager()->LoadResource(path, false, initData));

    if (font == nullptr) {
        SPDLOG_ERROR("Failed to load font: {}", name);
        return;
    }
    ImFontConfig fontConf = {};
    fontConf.FontDataOwnedByAtlas = false;
    mFonts[name] = io.Fonts->AddFontFromMemoryTTF(font->Data, font->DataSize, fontSize, &fontConf);
    RememberFontData(mFonts[name], font->Data, font->DataSize);
}

bool GameOverlay::LoadFontFile(const std::string& name, float fontSize, const std::string& filePath) {
    std::ifstream file(filePath, std::ios::binary | std::ios::ate);
    if (!file) {
        SPDLOG_ERROR("Failed to open font file: {}", filePath);
        return false;
    }
    const std::streamsize size = file.tellg();
    // Fonts are at least a few KB; anything huge is not worth putting in the atlas.
    if (size < 64 || size > 32 * 1024 * 1024) {
        SPDLOG_ERROR("Font file has an unusable size: {}", filePath);
        return false;
    }
    file.seekg(0);
    void* data = IM_ALLOC((size_t)size);
    if (!file.read(static_cast<char*>(data), size)) {
        IM_FREE(data);
        SPDLOG_ERROR("Failed to read font file: {}", filePath);
        return false;
    }
    // Only TrueType/OpenType (and collections): anything else would fail when the atlas is built.
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
    const bool isFont = (bytes[0] == 0 && bytes[1] == 1 && bytes[2] == 0 && bytes[3] == 0) ||
                        memcmp(bytes, "OTTO", 4) == 0 || memcmp(bytes, "true", 4) == 0 ||
                        memcmp(bytes, "ttcf", 4) == 0;
    if (!isFont) {
        IM_FREE(data);
        SPDLOG_ERROR("Not a TrueType/OpenType font: {}", filePath);
        return false;
    }
    ImFontConfig fontConf = {};
    fontConf.FontDataOwnedByAtlas = true; // the atlas frees the buffer
    ImFont* font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(data, (int)size, fontSize, &fontConf);
    if (font == nullptr) {
        return false;
    }
    mFonts[name] = font;
    RememberFontData(font, data, (size_t)size);
    return true;
}

struct GameOverlay::KerningData {
    std::vector<unsigned char> bytes;
    stbtt_fontinfo info{};
    bool ok = false;
};

void GameOverlay::RememberFontData(ImFont* font, const void* data, size_t size) {
    if (font == nullptr || data == nullptr || size == 0) {
        return;
    }
    auto kd = std::make_shared<KerningData>();
    kd->bytes.assign(static_cast<const unsigned char*>(data), static_cast<const unsigned char*>(data) + size);
    const int offset = stbtt_GetFontOffsetForIndex(kd->bytes.data(), 0);
    kd->ok = offset >= 0 && stbtt_InitFont(&kd->info, kd->bytes.data(), offset) != 0;
    mKerning[font] = kd;
}

float GameOverlay::KernAdvance(ImFont* font, float size, unsigned int left, unsigned int right) {
    auto it = mKerning.find(font);
    if (it == mKerning.end() || !it->second->ok || left == 0) {
        return 0.0f;
    }
    stbtt_fontinfo& info = it->second->info;
    const int kern = stbtt_GetCodepointKernAdvance(&info, (int)left, (int)right);
    if (kern == 0) {
        return 0.0f;
    }
    // Same scale ImGui rasterised the font at, then to the drawn size.
    return kern * stbtt_ScaleForPixelHeight(&info, font->FontSize) * (size / font->FontSize);
}

const std::vector<std::string>& GameOverlay::KernedPairs(const std::string& name) {
    auto known = mKernedPairs.find(name);
    if (known != mKernedPairs.end()) {
        return known->second;
    }
    std::vector<std::string>& pairs = mKernedPairs[name];
    ImFont* font = GetFont(name);
    if (font == nullptr) {
        return pairs;
    }
    // The strongest partner of each letter; digits and punctuation only if no letters are kerned.
    auto collect = [&](bool letters) {
        std::vector<std::pair<float, std::string>> found;
        for (unsigned int l = 33; l < 127; l++) {
            float best = 0.0f;
            unsigned int partner = 0;
            for (unsigned int r = 33; r < 127; r++) {
                if (letters != (std::isalpha((int)l) && std::isalpha((int)r))) {
                    continue;
                }
                const float kern = std::abs(KernAdvance(font, 1.0f, l, r));
                if (kern > best) {
                    best = kern;
                    partner = r;
                }
            }
            if (partner != 0) {
                found.push_back({ best, std::string{ (char)l, (char)partner } });
            }
        }
        std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (const auto& [kern, pair] : found) {
            pairs.push_back(pair);
        }
    };
    collect(true);
    if (pairs.empty()) {
        collect(false);
    }
    return pairs;
}

void GameOverlay::AddDialogueChar(const DialogueChar& character, uint32_t frame) {
    if (frame != mDialogueFrame || ImGui::GetTime() >= mDialogueExpire) {
        mDialogue.clear();
        mDialogueFrame = frame;
    }
    mDialogue.push_back(character);
    // A little longer than the title card: the game updates slower than it draws.
    mDialogueExpire = ImGui::GetTime() + 0.2;
}

void GameOverlay::SetDialogueSettings(const DialogueSettings& settings) {
    mDialogueSettings = settings;
}

void GameOverlay::DrawDialogue() {
    if (mDialogue.empty() || ImGui::GetTime() >= mDialogueExpire || !HasFont(mDialogueSettings.font)) {
        return;
    }
    auto gui = Context::GetRawInstance()->GetWindow()->GetGui();
    if (gui != nullptr && gui->GetMenu() != nullptr && gui->GetMenu()->IsVisible()) {
        return;
    }
    const DialogueSettings& set = mDialogueSettings;
    const TextStyle& style = set.style;
    const float screenW = GetScreenWidth();
    const float screenH = GetScreenHeight();
    // Text boxes are drawn in the middle 4:3 of the screen, 240 game pixels tall.
    const float k = screenH / 240.0f;
    const float left43 = (screenW - screenH * 4.0f / 3.0f) * 0.5f;
    const ImVec2 origin = ImGui::GetWindowPos();
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const bool bitmap = IsBitmapFont(set.font);
    const bool hasIcons = HasFont(set.iconFont);

    // Lines in drawing order; a line is the characters sharing a game y.
    std::vector<std::pair<size_t, size_t>> lines;
    for (size_t i = 0; i < mDialogue.size(); i++) {
        if (lines.empty() || mDialogue[i].pos.y != mDialogue[lines.back().first].pos.y) {
            lines.push_back({ i, i + 1 });
        } else {
            lines.back().second = i + 1;
        }
    }
    const float firstY = mDialogue.front().pos.y;

    for (const auto& [from, to] : lines) {
        const DialogueChar& first = mDialogue[from];
        // A picture font is sized by its cell, like the game's; other fonts by their line height.
        float size = first.cell * k * set.size * (bitmap ? 1.0f : 1.15f);
        // Width of this line in our font: our own advances, and the game's gaps (spaces, shifts) kept.
        auto measure = [&](float sz) {
            float x = 0.0f, expected = first.pos.x;
            unsigned int prev = 0;
            for (size_t i = from; i < to; i++) {
                const DialogueChar& c = mDialogue[i];
                x += (c.pos.x - expected) * k * set.size; // the game's own gap (spaces, shifts), sized with the text
                if (c.pictureSize.x > 0.0f) {
                    x += std::max(c.advance, c.pictureSize.x) * k;
                } else if (c.icon && hasIcons) {
                    x += c.advance * k;
                } else {
                    char utf8[5] = {};
                    ImTextCharToUtf8(utf8, c.code);
                    if (!bitmap && prev != 0) {
                        x += KernAdvance(GetFont(set.font), sz, prev, c.code) * style.kerning;
                    }
                    x += MeasureStyledLine(set.font, sz, utf8, style) + style.tracking * sz;
                }
                expected = c.pos.x + c.advance;
                prev = c.icon ? 0 : c.code;
            }
            return x;
        };
        float width = measure(size);
        float startX = first.pos.x * k;
        if (first.centred) {
            startX = first.lineCentreX * k - width * 0.5f;
        }
        // Too wide for the box: shrink this line until it fits.
        const float room = first.rightLimit * k - startX;
        if (width > room && room > 0.0f) {
            size *= room / width;
            width = measure(size);
        }
        const float y = (firstY + (first.pos.y - firstY) * style.leading) * k;

        float x = 0.0f, expected = first.pos.x;
        unsigned int prev = 0;
        for (size_t i = from; i < to; i++) {
            const DialogueChar& c = mDialogue[i];
            x += (c.pos.x - expected) * k * set.size;
            const ImVec2 at(origin.x + left43 + startX + x, origin.y + y);
            // The default white text takes the style's colour; the game's coloured words keep theirs.
            const bool isDefault = c.colour.x >= 0.99f && c.colour.y >= 0.99f && c.colour.z >= 0.99f;
            TextStyle charStyle = style;
            charStyle.color = isDefault ? style.color : ImVec4(c.colour.x, c.colour.y, c.colour.z, style.color.w);
            if (c.pictureSize.x > 0.0f) {
                const float room = std::max(c.advance, c.pictureSize.x) * k;
                const ImVec2 half(c.pictureSize.x * k * 0.5f, c.pictureSize.y * k * 0.5f);
                const ImVec2 mid(at.x + room * 0.5f, at.y + size * 0.5f);
                drawList->AddImage(c.picture, ImVec2(mid.x - half.x, mid.y - half.y),
                                   ImVec2(mid.x + half.x, mid.y + half.y), ImVec2(0, 0), ImVec2(1, 1),
                                   ImGui::GetColorU32(ImVec4(1.0f, 1.0f, 1.0f, c.colour.w)));
                x += room;
            } else if (c.icon && hasIcons) {
                // Button icons: the game's own pictures, in the button's colour, at the game's size.
                TextStyle iconStyle = charStyle;
                iconStyle.color = ImVec4(c.colour.x, c.colour.y, c.colour.z, 1.0f);
                iconStyle.baseline = 0.0f;
                char utf8[5] = {};
                ImTextCharToUtf8(utf8, c.code);
                DrawStyledLine(drawList, set.iconFont, c.cell * k, ImVec2(at.x, origin.y + first.pos.y * k), utf8,
                               iconStyle, c.colour.w);
                x += c.advance * k;
            } else {
                char utf8[5] = {};
                ImTextCharToUtf8(utf8, c.code);
                if (!bitmap && prev != 0) {
                    const float kern = KernAdvance(GetFont(set.font), size, prev, c.code) * style.kerning;
                    x += kern;
                }
                DrawStyledLine(drawList, set.font, size, ImVec2(origin.x + left43 + startX + x, at.y), utf8, charStyle,
                               c.colour.w);
                x += MeasureStyledLine(set.font, size, utf8, style) + style.tracking * size;
            }
            expected = c.pos.x + c.advance;
            prev = c.icon ? 0 : c.code;
        }
    }
}

void GameOverlay::SetTitleCardStyle(const TextStyle& style) {
    mTitleStyle = style;
}

void GameOverlay::SetTitleCardBanner(ImTextureID texture, ImVec2 pixels, float scale, ImVec2 offset) {
    mBannerTexture = texture;
    mBannerPixels = pixels;
    mBannerScale = scale;
    mBannerOffset = offset;
}

void GameOverlay::RegisterBitmapFont(const std::string& name, const BitmapFont& font) {
    mBitmapFonts[name] = font;
}

bool GameOverlay::IsBitmapFont(const std::string& name) {
    return mBitmapFonts.count(name) != 0;
}

GameOverlay::Layout GameOverlay::LayOut(const std::string& fontName, float size, const std::string& text,
                                        const TextStyle& style) {
    Layout layout;
    ImFont* font = GetFont(fontName);
    auto bitmap = mBitmapFonts.find(fontName);
    const bool isBitmap = bitmap != mBitmapFonts.end();
    if (font == nullptr && !isBitmap) {
        return layout;
    }
    float x = 0.0f;
    unsigned int prev = 0;
    for (const char* s = text.c_str(); *s != 0;) {
        unsigned int c = 0;
        s += ImTextCharFromUtf8(&c, s, nullptr);
        if (c == 0) {
            break;
        }
        float advance = 0.0f;
        if (isBitmap) {
            auto g = bitmap->second.glyphs.find(c);
            if (g == bitmap->second.glyphs.end()) {
                continue; // the game has no picture for it
            }
            advance = g->second.advance * size;
        } else {
            x += KernAdvance(font, size, prev, c) * style.kerning;
            advance = font->GetCharAdvance((ImWchar)c) * (size / font->FontSize);
        }
        if (!layout.glyphs.empty()) {
            x += style.tracking * size; // between characters, not after the last
        }
        layout.glyphs.push_back({ c, x });
        x += advance;
        prev = c;
    }
    layout.width = x;
    return layout;
}

float GameOverlay::MeasureStyledLine(const std::string& font, float size, const std::string& text,
                                     const TextStyle& style) {
    return LayOut(font, size, text, style).width;
}

void GameOverlay::DrawStyledLine(ImDrawList* drawList, const std::string& fontName, float size, ImVec2 pos,
                                 const std::string& text, const TextStyle& style, float alpha) {
    if (drawList == nullptr) {
        return;
    }
    const Layout layout = LayOut(fontName, size, text, style);
    ImFont* font = GetFont(fontName);
    auto bitmap = mBitmapFonts.find(fontName);
    const bool isBitmap = bitmap != mBitmapFonts.end();
    pos.y -= style.baseline * size;
    auto drawAll = [&](ImVec2 offset, ImVec4 colour) {
        const ImU32 col = ImGui::ColorConvertFloat4ToU32(colour);
        for (const auto& [c, gx] : layout.glyphs) {
            const ImVec2 p(std::floor(pos.x + gx + offset.x), std::floor(pos.y + offset.y));
            if (isBitmap) {
                const BitmapFont::Glyph& g = bitmap->second.glyphs.at(c);
                drawList->AddImage(bitmap->second.texture, p, ImVec2(p.x + size, p.y + size), g.uv0, g.uv1, col);
            } else {
                font->RenderChar(drawList, size, p, col, (ImWchar)c);
            }
        }
    };
    if (style.shadow && style.shadowColor.w > 0.0f) {
        const ImVec2 off(style.shadowOffset.x * size, style.shadowOffset.y * size);
        ImVec4 sc = style.shadowColor;
        sc.w *= alpha;
        const float soft = style.shadowSoftness * size;
        if (soft < 0.5f) {
            drawAll(off, sc);
        } else {
            // Soft shadow: the shape repeated on two rings, each copy faint, so the edges fade.
            const int kSamples = 12;
            ImVec4 each = sc;
            each.w = sc.w * 0.22f;
            drawAll(off, each);
            for (int i = 0; i < kSamples; i++) {
                const float a = (float)i / kSamples * 6.2831853f;
                const float r = (i % 2 == 0) ? soft : soft * 0.5f;
                drawAll(ImVec2(off.x + std::cos(a) * r, off.y + std::sin(a) * r), each);
            }
        }
    }
    ImVec4 tc = style.color;
    tc.w *= alpha;
    drawAll(ImVec2(0.0f, 0.0f), tc);
}

ImFont* GameOverlay::GetFont(const std::string& name) {
    auto it = mFonts.find(name);
    return it != mFonts.end() ? it->second : nullptr;
}

bool GameOverlay::HasFont(const std::string& name) {
    auto it = mFonts.find(name);
    return (it != mFonts.end() && it->second != nullptr) || mBitmapFonts.count(name) != 0;
}

bool GameOverlay::SetTitleCard(const std::string& font, const std::string& text, float alpha, bool centered) {
    if (!HasFont(font)) {
        return false;
    }
    mTitleFont = font;
    mTitleText = text;
    mTitleAlpha = alpha;
    mTitleCentered = centered;
    mTitleExpire = ImGui::GetTime() + 0.15;
    return true;
}

void GameOverlay::DrawTitleCard() {
    if (mTitleText.empty() || mTitleAlpha <= 0.0f || ImGui::GetTime() >= mTitleExpire || !HasFont(mTitleFont)) {
        return;
    }
    // The overlay sits above every window, so while the menu is open the card would cover it.
    // Hidden instead (the menu's backdrop shows the game without it anyway).
    auto gui = Context::GetRawInstance()->GetWindow()->GetGui();
    if (gui != nullptr && gui->GetMenu() != nullptr && gui->GetMenu()->IsVisible()) {
        return;
    }
    const float screenW = GetScreenWidth();
    const float screenH = GetScreenHeight();
    // Fonts: one line is about 6.5% of the screen height. The game's own letters keep their
    // size: a 12-pixel cell on the 240-line screen.
    const float size = IsBitmapFont(mTitleFont) ? screenH * (12.0f / 240.0f) : screenH * 0.065f;
    const float lineH = size * mTitleStyle.leading;

    // The game pads its lines with spaces to place them in its own banner: drop them.
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= mTitleText.size()) {
        size_t nl = mTitleText.find('\n', start);
        std::string line = mTitleText.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        size_t first = line.find_first_not_of(' ');
        size_t last = line.find_last_not_of(' ');
        line = first == std::string::npos ? "" : line.substr(first, last - first + 1);
        if (!line.empty()) {
            lines.push_back(line);
        }
        if (nl == std::string::npos) {
            break;
        }
        start = nl + 1;
    }

    // Leading spaces the lines apart; the block is still one font size tall per line at 100%.
    const float blockH = lines.empty() ? 0.0f : lineH * (float)(lines.size() - 1) + size;
    const float area43W = screenH * 4.0f / 3.0f;
    const float left43 = (screenW - area43W) * 0.5f;
    // Day/night announcements: middle of the screen. Area names: where the game's title bar sits.
    float y = mTitleCentered ? (screenH - blockH) * 0.5f : screenH * (74.0f / 240.0f) - blockH * 0.5f;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetWindowPos();
    const float textLeft = left43 + area43W * (30.0f / 320.0f);

    // Banner picture: centred on the text block. Baseline is left out on purpose, so it moves
    // the text against the banner (to line a font up with it) rather than both together.
    if (mBannerTexture != nullptr && mBannerPixels.x > 0.0f && mBannerPixels.y > 0.0f) {
        float widest = 0.0f;
        for (const auto& line : lines) {
            widest = std::max(widest, MeasureStyledLine(mTitleFont, size, line, mTitleStyle));
        }
        const float centreX = mTitleCentered ? screenW * 0.5f : textLeft + widest * 0.5f;
        const float centreY = y + blockH * 0.5f;
        const float k = mBannerScale * screenH / 1080.0f;
        const ImVec2 half(mBannerPixels.x * k * 0.5f, mBannerPixels.y * k * 0.5f);
        const ImVec2 c(origin.x + centreX + mBannerOffset.x * screenH, origin.y + centreY + mBannerOffset.y * screenH);
        drawList->AddImage(mBannerTexture, ImVec2(c.x - half.x, c.y - half.y), ImVec2(c.x + half.x, c.y + half.y),
                           ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                           ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, mTitleAlpha)));
    }
    for (const auto& line : lines) {
        const float w = MeasureStyledLine(mTitleFont, size, line, mTitleStyle);
        const float x = mTitleCentered ? (screenW - w) * 0.5f : textLeft;
        DrawStyledLine(drawList, mTitleFont, size, ImVec2(origin.x + x, origin.y + y), line, mTitleStyle,
                       mTitleAlpha);
        y += lineH;
    }
}

void GameOverlay::TextDraw(float x, float y, bool shadow, ImVec4 color, const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, IM_ARRAYSIZE(buf), fmt, args);
    buf[IM_ARRAYSIZE(buf) - 1] = 0;
    va_end(args);

    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushFont(mFonts[mCurrentFont]);
    if (shadow) {
        ImGui::SetCursorPos(ImVec2(x + 1, y + 1));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(.0f, .0f, .0f, color.w));
        ImGui::Text(buf, args);
    }
    ImGui::PopStyleColor();
    ImGui::SetCursorPos(ImVec2(x, y));
    ImGui::Text(buf, args);
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

void GameOverlay::TextDrawNotification(float duration, bool shadow, const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, IM_ARRAYSIZE(buf), fmt, args);
    buf[IM_ARRAYSIZE(buf) - 1] = 0;
    va_end(args);
    mRegisteredOverlays[StringHelper::Sprintf("NotificationID:%d%d", rand(), mRegisteredOverlays.size())] =
        Overlay({ OverlayType::NOTIFICATION, buf, duration, duration });
    mNeedsCleanup = true;
}

void GameOverlay::ClearNotifications() {
    for (auto it = mRegisteredOverlays.begin(); it != mRegisteredOverlays.end();) {
        if (it->second.Type == OverlayType::NOTIFICATION) {
            it = mRegisteredOverlays.erase(it);
        } else {
            ++it;
        }
    }
}

void GameOverlay::CleanupNotifications() {
    if (!mNeedsCleanup) {
        return;
    }

    for (auto it = mRegisteredOverlays.begin(); it != mRegisteredOverlays.end();) {
        if (it->second.Type == OverlayType::NOTIFICATION && it->second.duration <= 0.0f) {
            it = mRegisteredOverlays.erase(it);
        } else {
            ++it;
        }
    }
    mNeedsCleanup = false;
}

float GameOverlay::GetScreenWidth() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    return viewport->Size.x;
}

float GameOverlay::GetScreenHeight() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    return viewport->Size.y;
}

float GameOverlay::GetStringWidth(const char* text) {
    return CalculateTextSize(text).x;
}

ImVec2 GameOverlay::CalculateTextSize(const char* text, const char* textEnd, bool shortenText, float wrapWidth) {
    ImGuiContext& g = *GImGui;

    const char* textDisplayEnd;
    if (shortenText) {
        textDisplayEnd = ImGui::FindRenderedTextEnd(text, textEnd); // Hide anything after a '##' string
    } else {
        textDisplayEnd = textEnd;
    }

    ImFont* font = mCurrentFont == "Default" ? g.Font : mFonts[mCurrentFont];
    const float fontSize = font->FontSize;
    if (text == textDisplayEnd) {
        return ImVec2(0.0f, fontSize);
    }
    ImVec2 textSize = font->CalcTextSizeA(fontSize, FLT_MAX, wrapWidth, text, textDisplayEnd, NULL);

    // Round
    // FIXME: This has been here since Dec 2015 (7b0bf230) but down the line we want this out.
    // FIXME: Investigate using ceilf or e.g.
    // - https://git.musl-libc.org/cgit/musl/tree/src/math/ceilf.c
    // - https://embarkstudios.github.io/rust-gpu/api/src/libm/math/ceilf.rs.html
    textSize.x = IM_FLOOR(textSize.x + 0.99999f);

    return textSize;
}

void GameOverlay::Init() {
    Context::GetRawInstance()->GetResourceManager()->GetResourceLoader()->RegisterResourceFactory(
        std::make_shared<ResourceFactoryBinaryFontV0>(), RESOURCE_FORMAT_BINARY, "Font",
        static_cast<uint32_t>(RESOURCE_TYPE_FONT), 0);
}

void GameOverlay::SetCurrentFont(const std::string& name) {
    if (mFonts[name] == nullptr) {
        SPDLOG_ERROR("Failed to set current font: {}", name);
        return;
    }

    mCurrentFont = name;
    Ship::Context::GetRawInstance()->GetConsoleVariables()->SetString(CVAR_GAME_OVERLAY_FONT, name.c_str());
    Context::GetRawInstance()->GetWindow()->GetGui()->SaveConsoleVariablesNextFrame();
}

void GameOverlay::DrawSettings() {
    ImGui::Text("Overlays Text Font");
    if (ImGui::BeginCombo("##TextFont", mCurrentFont.c_str())) {
        for (auto& [name, font] : mFonts) {
            if (ImGui::Selectable(name.c_str(), name == mCurrentFont)) {
                SetCurrentFont(name);
            }
        }
        ImGui::EndCombo();
    }
}

void GameOverlay::Draw() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();

    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::Begin("GameOverlay", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoInputs);

    CleanupNotifications();

    float textY = 50;
    float notY = 0;

    for (auto& [key, overlay] : mRegisteredOverlays) {

        if (overlay.Type == OverlayType::TEXT) {
            const char* text = overlay.Value.c_str();
            const auto var = Ship::Context::GetRawInstance()->GetConsoleVariables()->Get(text);
            ImVec4 color = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);

            switch (var->Type) {
                case ConsoleVariableType::Float:

                    TextDraw(30, textY, true, color, "%s %.2f", text, var->Float);
                    break;
                case ConsoleVariableType::Integer:
                    TextDraw(30, textY, true, color, "%s %d", text, var->Integer);
                    break;
                case ConsoleVariableType::String:
                    TextDraw(30, textY, true, color, "%s %s", text, var->String);
                    break;
                case ConsoleVariableType::Color:
                    TextDraw(30, textY, true, color, "%s (%u, %u, %u, %u)", text, var->Color.r, var->Color.g,
                             var->Color.b, var->Color.a);
                    break;
                case ConsoleVariableType::Color24:
                    TextDraw(30, textY, true, color, "%s (%u, %u, %u)", text, var->Color24.r, var->Color24.g,
                             var->Color24.b);
                    break;
            }

            free((void*)text);
            textY += 30;
        }

        if (overlay.Type == OverlayType::NOTIFICATION && overlay.duration > 0) {
            const char* text = overlay.Value.c_str();
            const float duration = overlay.duration / overlay.fadeTime;

            const ImVec4 color = ImVec4(1.0f, 1.0f, 1.0f, duration);
#ifdef __ANDROID__
            const float textWidth = GetStringWidth(overlay.Value.c_str()) * 2.0f;
            const float textOffset = 40.0f * 2.0f;
#else
            const float textWidth = GetStringWidth(overlay.Value.c_str());
            const float textOffset = 40.0f;
#endif

            TextDraw(GetScreenWidth() - textWidth - textOffset, GetScreenHeight() - textOffset - notY, true, color,
                     text);
            notY += 30;
            overlay.duration -= .05f;
        }
    }

    DrawDialogue();
    DrawTitleCard();
    ImGui::End();
}

ImGuiID GameOverlay::GetID() {
    static ImGuiID windowID = 0;
    if (windowID != 0) {
        return windowID;
    }
    ImGuiWindow* window = ImGui::FindWindowByName("GameOverlay");
    if (window == NULL) {
        return 0;
    }
    windowID = window->ID;
    return windowID;
}
} // namespace Ship
