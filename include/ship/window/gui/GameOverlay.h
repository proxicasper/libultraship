#pragma once
#include <string>
#include <vector>
#include <memory>

#include "ship/debug/Console.h"
#include <imgui.h>
#include <unordered_map>
#include "ship/resource/ResourceManager.h"

namespace Ship {

/**
 * @brief How styled overlay text (title cards, dialogue) is drawn. Lengths are in em: fractions
 *        of the drawn font size, so a style looks the same at any screen size.
 */
struct TextStyle {
    ImVec4 color = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    bool shadow = false;
    ImVec4 shadowColor = ImVec4(0.0f, 0.0f, 0.0f, 0.75f);
    ImVec2 shadowOffset = ImVec2(0.05f, 0.05f); // em, +x right, +y down
    float shadowSoftness = 0.0f;                // em, blur radius
    float kerning = 1.0f;                       // scale of the font's own pair kerning (0 = off)
    float tracking = 0.0f;                      // em added after every character
    float leading = 1.0f;                       // line height, times the font's own
    float baseline = 0.0f;                      // em, +up
};

/** @brief One dialogue character as the game would have drawn it (game screen units, 320x240). */
struct DialogueChar {
    unsigned int code = 0;               // in the chosen font (Unicode, or the picture font's own code)
    bool icon = false;                   // a button icon: drawn from DialogueSettings::iconFont
    ImTextureID picture = {};            // an icon's own picture, drawn instead of the icon font's
    ImVec2 pictureSize = ImVec2(0.0f, 0.0f); // in game pixels
    ImVec2 pos = ImVec2(0.0f, 0.0f);    // top-left of the game's letter cell
    ImVec4 colour = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    float cell = 12.0f;                  // the game's letter cell size
    float advance = 0.0f;                // the game's own advance for this character
    bool centred = false;                // the game centres this line
    float lineCentreX = 160.0f;          // where a centred line is centred
    float rightLimit = 320.0f;           // the text box's inner right edge
};

/** @brief How custom dialogue text is drawn. */
struct DialogueSettings {
    std::string font;     // font name (ImFont or picture font)
    std::string iconFont; // picture font holding the button icons (the game's letters)
    TextStyle style;
    float size = 1.0f;    // times the game's letter size
};

/**
 * @brief A font made of pictures (like the game's own letters): one square cell per character
 *        in a single texture. Drawn at "size" pixels per cell.
 */
struct BitmapFont {
    struct Glyph {
        ImVec2 uv0, uv1;
        float advance; // fraction of the cell width
    };
    ImTextureID texture = nullptr;
    std::unordered_map<unsigned int, Glyph> glyphs;
};


/** @brief Identifies the type of an overlay item rendered by GameOverlay. */
enum class OverlayType {
    TEXT,         ///< A fixed-position text label.
    IMAGE,        ///< An image drawn at a screen position.
    NOTIFICATION, ///< A transient notification that fades out after a duration.
};

/**
 * @brief An active overlay item managed by GameOverlay.
 */
struct Overlay {
    OverlayType Type;  ///< Discriminator for the overlay kind.
    std::string Value; ///< Text content or resource path, depending on Type.
    float fadeTime;    ///< Remaining fade-out time in seconds (notifications only).
    float duration;    ///< Total display duration in seconds (notifications only).
};

/**
 * @brief Renders on-screen timed notification messages.
 *
 * GameOverlay draws directly into the "game" ImGui viewport using a custom font
 * loaded from the archive. It is owned by Gui and is accessible via
 * Gui::GetGameOverlay().
 *
 * Fonts are loaded with LoadFont() and selected with SetCurrentFont(). Text can be
 * drawn at an arbitrary screen position with TextDraw(), or posted as a timed
 * notification with TextDrawNotification().
 */
class GameOverlay {
  public:
    GameOverlay();
    virtual ~GameOverlay();

    /** @brief Initialises the overlay and loads the default font. */
    void Init();

    /**
     * @brief Loads a font from an archive resource and registers it under @p name.
     * @param name       Cache key used by SetCurrentFont() and TextDraw().
     * @param fontSize   Point size.
     * @param identifier ResourceIdentifier of the font file within the archive.
     */
    void LoadFont(const std::string& name, float fontSize, const ResourceIdentifier& identifier);

    /**
     * @brief Loads a font from a virtual archive path and registers it under @p name.
     * @param name     Cache key.
     * @param fontSize Point size.
     * @param path     Virtual path of the font file within the archive.
     */
    void LoadFont(const std::string& name, float fontSize, const std::string& path);

    /**
     * @brief Loads a .ttf/.otf file from disk (outside the archives) and registers it under @p name.
     *        Must be called before the font atlas is built, like the other LoadFont() calls.
     * @return false if the file can't be read or isn't a usable font.
     */
    bool LoadFontFile(const std::string& name, float fontSize, const std::string& filePath);

    /** @brief Whether a font was loaded under this name. */
    bool HasFont(const std::string& name);

    /** @brief The font loaded under this name, or nullptr. */
    ImFont* GetFont(const std::string& name);

    /** @brief Style for the title cards set by SetTitleCard(). */
    void SetTitleCardStyle(const TextStyle& style);

    /**
     * @brief Picture drawn behind the title card text, centred on it (nullptr texture: none).
     * @param pixels Image size; drawn at pixels * scale * (screen height / 1080).
     * @param offset Nudge from the text centre, as fractions of the screen height (+x right, +y down).
     */
    void SetTitleCardBanner(ImTextureID texture, ImVec2 pixels, float scale, ImVec2 offset);

    /** @brief Registers a picture font under @p name (usable wherever a font name is taken). */
    void RegisterBitmapFont(const std::string& name, const BitmapFont& font);

    /** @brief Whether the named font is a picture font (sized by cell, not by line). */
    bool IsBitmapFont(const std::string& name);

    /**
     * @brief The letter pairs this font's own kerning changes the most (like "AV"), strongest
     *        first, each starting with a different letter. Empty: the font has no kerning.
     */
    const std::vector<std::string>& KernedPairs(const std::string& name);

    /** @brief Width of one line of UTF-8 text in the named font, with @p style, at @p size pixels. */
    float MeasureStyledLine(const std::string& font, float size, const std::string& text, const TextStyle& style);

    /**
     * @brief Draws one line of UTF-8 text with @p style: kerning and tracking between characters,
     *        baseline shift, optional (soft) shadow. @p pos is the line's top-left before the shift.
     * @param alpha Fades text and shadow together (title card fade in/out).
     */
    void DrawStyledLine(ImDrawList* drawList, const std::string& font, float size, ImVec2 pos,
                        const std::string& text, const TextStyle& style, float alpha = 1.0f);

    /**
     * @brief Shows a scene title card ("South Clock Town", "Dawn of the First Day") in the named
     *        font. The game calls this every frame the title is on screen; it disappears shortly
     *        after the calls stop.
     * @param centered true for the day/night announcements (middle of the screen); area names
     *        sit where the game's own title bar is.
     * @return false if the font isn't loaded (the caller then draws the text itself).
     */
    bool SetTitleCard(const std::string& font, const std::string& text, float alpha, bool centered);

    /**
     * @brief Selects the font used for subsequent TextDraw() and notification calls.
     * @param name Cache key registered via LoadFont().
     */
    void SetCurrentFont(const std::string& name);

    /**
     * @brief Adds one dialogue character for game frame @p frame. A new frame number starts a new
     *        set; the latest set is drawn until characters stop arriving.
     */
    void AddDialogueChar(const DialogueChar& character, uint32_t frame);
    /** @brief Font and style for dialogue added with AddDialogueChar(). */
    void SetDialogueSettings(const DialogueSettings& settings);

    /** @brief Renders all active overlays for the current frame. Called by Gui::DrawGame(). */
    void Draw();

    /** @brief Renders the overlay settings panel (font selector, position, etc.) in ImGui. */
    void DrawSettings();

    /**
     * @brief Returns the pixel width of @p text using the currently selected font.
     * @param text Null-terminated string to measure.
     */
    float GetStringWidth(const char* text);

    /**
     * @brief Calculates the bounding box of the given text.
     * @param text        Text to measure.
     * @param textEnd     Optional end pointer (nullptr = measure until null terminator).
     * @param shortenText If true, the text may be clipped to @p wrapWidth.
     * @param wrapWidth   Maximum width before wrapping (-1 = no wrap).
     * @return Bounding size in pixels.
     */
    ImVec2 CalculateTextSize(const char* text, const char* textEnd = NULL, bool shortenText = false,
                             float wrapWidth = -1.0f);

    /**
     * @brief Draws @p text at the given screen position, optionally with a drop shadow.
     * @param x      Screen X coordinate in pixels.
     * @param y      Screen Y coordinate in pixels.
     * @param shadow If true, renders a black shadow one pixel behind the text.
     * @param color  RGBA colour of the text.
     * @param text   printf-style format string.
     */
    void TextDraw(float x, float y, bool shadow, ImVec4 color, const char* text, ...);

    /**
     * @brief Posts a timed notification message that fades out automatically.
     * @param duration Total display time in seconds.
     * @param shadow   If true, renders a drop shadow.
     * @param fmt      printf-style format string.
     */
    void TextDrawNotification(float duration, bool shadow, const char* fmt, ...);

    /** @brief Immediately removes all active notification overlays. */
    void ClearNotifications();

    /**
     * @brief Returns the ImGui ID of the overlay's invisible host window.
     *
     * Useful for docking or focus management.
     */
    ImGuiID GetID();

  protected:
    /** @brief Returns the current game viewport width in pixels. */
    float GetScreenWidth();
    /** @brief Returns the current game viewport height in pixels. */
    float GetScreenHeight();

  private:
    std::unordered_map<std::string, ImFont*> mFonts;
    std::unordered_map<std::string, Overlay> mRegisteredOverlays;
    std::string mCurrentFont = "Default";
    bool mNeedsCleanup = false;
    std::string mTitleFont;
    std::string mTitleText;
    float mTitleAlpha = 0.0f;
    bool mTitleCentered = false;
    double mTitleExpire = 0.0;
    TextStyle mTitleStyle;
    ImTextureID mBannerTexture = nullptr;
    ImVec2 mBannerPixels = ImVec2(0.0f, 0.0f);
    float mBannerScale = 1.0f;
    ImVec2 mBannerOffset = ImVec2(0.0f, 0.0f);
    // Raw font files kept for kerning lookups (ImGui itself ignores kerning).
    struct KerningData;
    std::unordered_map<ImFont*, std::shared_ptr<KerningData>> mKerning;
    std::unordered_map<std::string, std::vector<std::string>> mKernedPairs; // worked out on first use
    std::unordered_map<std::string, BitmapFont> mBitmapFonts;
    // One line laid out: each character and its x offset from the line start, plus the width.
    struct Layout {
        std::vector<std::pair<unsigned int, float>> glyphs;
        float width = 0.0f;
    };
    Layout LayOut(const std::string& font, float size, const std::string& text, const TextStyle& style);
    void RememberFontData(ImFont* font, const void* data, size_t size);
    float KernAdvance(ImFont* font, float size, unsigned int left, unsigned int right);

    /** @brief Draws the dialogue text added with AddDialogueChar(), if it is still current. */
    void DrawDialogue();
    std::vector<DialogueChar> mDialogue;
    uint32_t mDialogueFrame = 0;
    double mDialogueExpire = 0.0;
    DialogueSettings mDialogueSettings;

    /** @brief Draws the title card set by SetTitleCard(), if it is still current. */
    void DrawTitleCard();

    /** @brief Removes expired notification overlays from mRegisteredOverlays. */
    void CleanupNotifications();
};
} // namespace Ship
