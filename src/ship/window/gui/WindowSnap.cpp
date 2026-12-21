#include "ship/window/gui/WindowSnap.h"

#include <algorithm>
#include <cmath>
#include <map>
#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include <imgui.h>
#include <imgui_internal.h>

#include "ship/Context.h"
#include "ship/config/ConsoleVariable.h"

namespace Ship {
namespace {

enum class Zone { None, Whole, Left, Right, Bottom, TopLeft, TopRight, BottomLeft, BottomRight };

constexpr float kSnapSeconds = 0.16f;
constexpr float kCorner = 0.2f;      // how much of a side belongs to its corners, each
constexpr float kPullAway = 10.0f;   // pixels before a snapped window lets go
constexpr float kSettleSeconds = 0.5f;

struct State {
    bool known = false;
    Zone zone = Zone::None;
    ImVec2 before;       // its size before it snapped
    ImRect placed;       // where the player put it, counted from the game's corner...
    ImVec2 placedIn;     // ...when the game was this large
    ImRect now;          // where it was put last
    bool gliding = false;
    ImRect from;
    float t = 0.0f;
};

std::map<ImGuiID, State> sStates;
ImVec2 sAreaSize;
float sSettled = 0.0f;
bool sFullscreen = false;
ImGuiID sMoving = 0;
Zone sZone = Zone::None;
float sPreview = 0.0f; // how far the outline has come
ImRect sPreviewFrom, sPreviewNow;

ImRect Area() {
    const ImGuiViewport* main = ImGui::GetMainViewport();
    return ImRect(main->WorkPos, main->WorkPos + main->WorkSize);
}

bool MouseInGame() {
    const ImGuiViewport* main = ImGui::GetMainViewport();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    return ImGui::IsMousePosValid() && mouse.x >= main->Pos.x && mouse.y >= main->Pos.y &&
           mouse.x <= main->Pos.x + main->Size.x && mouse.y <= main->Pos.y + main->Size.y;
}

// Halves and quarters meet exactly, to the pixel.
ImRect ZoneRect(Zone zone, const ImRect& area) {
    const float x = std::floor((area.Min.x + area.Max.x) * 0.5f), y = std::floor((area.Min.y + area.Max.y) * 0.5f);
    ImRect r = area;
    if (zone == Zone::Left || zone == Zone::TopLeft || zone == Zone::BottomLeft) {
        r.Max.x = x;
    } else if (zone == Zone::Right || zone == Zone::TopRight || zone == Zone::BottomRight) {
        r.Min.x = x;
    }
    if (zone == Zone::TopLeft || zone == Zone::TopRight) {
        r.Max.y = y;
    } else if (zone == Zone::Bottom || zone == Zone::BottomLeft || zone == Zone::BottomRight) {
        r.Min.y = y;
    }
    return r;
}

Zone ZoneAt(const ImVec2& mouse, const ImRect& area) {
    const float edge = std::max(8.0f, std::floor(area.GetHeight() * 0.012f));
    const bool left = mouse.x < area.Min.x + edge, right = mouse.x >= area.Max.x - edge;
    const bool top = mouse.y < area.Min.y + edge, bottom = mouse.y >= area.Max.y - edge;
    if (!left && !right && !top && !bottom) {
        return Zone::None;
    }
    const float u = (mouse.x - area.Min.x) / std::max(area.GetWidth(), 1.0f);
    const float v = (mouse.y - area.Min.y) / std::max(area.GetHeight(), 1.0f);
    const bool nearLeft = left || u < kCorner, nearRight = right || u > 1.0f - kCorner;
    const bool nearTop = top || v < kCorner, nearBottom = bottom || v > 1.0f - kCorner;
    if (nearTop && (nearLeft || nearRight)) {
        return nearLeft ? Zone::TopLeft : Zone::TopRight;
    }
    if (nearBottom && (nearLeft || nearRight)) {
        return nearLeft ? Zone::BottomLeft : Zone::BottomRight;
    }
    return left ? Zone::Left : right ? Zone::Right : top ? Zone::Whole : Zone::Bottom;
}

bool Resizable(const ImGuiWindow* window) {
    return (window->Flags & (ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) == 0;
}

bool Snaps(const ImGuiWindow* window) {
    return Resizable(window) && (window->Flags & ImGuiWindowFlags_NoTitleBar) == 0 && !window->Collapsed;
}

bool Ours(const ImGuiWindow* window) {
    return window->WasActive && !window->IsFallbackWindow && window->DockNode == nullptr && !window->DockIsActive &&
           (window->Flags & (ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip |
                             ImGuiWindowFlags_NoMove)) == 0 &&
           window->Viewport == ImGui::GetMainViewport();
}

ImRect Rect(const ImGuiWindow* window) {
    return ImRect(window->Pos, window->Pos + (window->Collapsed ? window->Size : window->SizeFull));
}

// Moved inside, and made smaller only if it wouldn't fit.
ImRect Inside(const ImRect& rect, const ImRect& area, bool resizable) {
    const ImVec2 size = resizable ? ImMin(rect.GetSize(), area.GetSize()) : rect.GetSize();
    const ImVec2 at = ImMax(ImMin(rect.Min, area.Max - size), area.Min);
    return ImRect(at, at + size);
}

void Put(ImGuiWindow* window, State& state, const ImRect& rect) {
    const ImVec2 at = ImTrunc(rect.Min + ImVec2(0.5f, 0.5f)), size = ImTrunc(rect.Max + ImVec2(0.5f, 0.5f)) - at;
    ImGui::SetWindowPos(window, at, ImGuiCond_Always);
    if (Resizable(window) && !window->Collapsed) {
        ImGui::SetWindowSize(window, size, ImGuiCond_Always);
    }
    state.now = ImRect(at, at + (Resizable(window) && !window->Collapsed ? size : Rect(window).GetSize()));
}

void Remember(State& state, const ImRect& rect, const ImRect& area) {
    state.known = true;
    state.placed = ImRect(rect.Min - area.Min, rect.Max - area.Min);
    state.placedIn = area.GetSize();
}

// Its share of the game, at the game's size now.
ImRect Share(const ImGuiWindow* window, const State& state, const ImRect& area) {
    if (state.zone != Zone::None) {
        return ZoneRect(state.zone, area);
    }
    const ImVec2 by = area.GetSize() / ImMax(state.placedIn, ImVec2(1.0f, 1.0f));
    const ImVec2 least = ImMin(state.placed.GetSize(), ImVec2(260.0f, 180.0f));
    const ImVec2 size = Resizable(window) ? ImMax(state.placed.GetSize() * by, least) : Rect(window).GetSize();
    const ImVec2 at = area.Min + state.placed.Min * by;
    return Inside(ImRect(at, at + size), area, Resizable(window));
}

bool Same(const ImRect& a, const ImRect& b) {
    return std::abs(a.Min.x - b.Min.x) < 1.5f && std::abs(a.Min.y - b.Min.y) < 1.5f &&
           std::abs(a.Max.x - b.Max.x) < 1.5f && std::abs(a.Max.y - b.Max.y) < 1.5f;
}

float Ease(float t) {
    const float left = 1.0f - std::clamp(t, 0.0f, 1.0f);
    return 1.0f - left * left * left;
}

ImRect Between(const ImRect& a, const ImRect& b, float t) {
    return ImRect(ImLerp(a.Min, b.Min, t), ImLerp(a.Max, b.Max, t));
}

void Glide(ImGuiWindow* window, State& state) {
    state.gliding = true;
    state.from = Rect(window);
    state.t = 0.0f;
}

// The window in the player's hand.
void Drag(ImGuiWindow* window, const ImRect& area) {
    ImGuiContext& g = *GImGui;
    State& state = sStates[window->ID];
    state.gliding = false;
    sZone = Zone::None;
    if (state.zone != Zone::None) {
        const ImVec2 pulled = g.IO.MousePos - g.IO.MouseClickedPos[0];
        if (pulled.x * pulled.x + pulled.y * pulled.y < kPullAway * kPullAway) {
            ImGui::SetWindowPos(window, state.now.Min, ImGuiCond_Always);
            return;
        }
        // Its old size, with the mouse as far along the title bar as before.
        state.zone = Zone::None;
        g.ActiveIdClickOffset.x *= state.before.x / std::max(window->SizeFull.x, 1.0f);
        ImGui::SetWindowSize(window, state.before, ImGuiCond_Always);
        ImGui::SetWindowPos(window, g.IO.MousePos - g.ActiveIdClickOffset, ImGuiCond_Always);
    }
    if (!MouseInGame() || window->Viewport != ImGui::GetMainViewport()) {
        return;
    }
    ImGui::SetWindowPos(window, Inside(Rect(window), area, Resizable(window)).Min, ImGuiCond_Always);
    if (Snaps(window) && ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left)) {
        sZone = ZoneAt(g.IO.MousePos, area);
    }
}

// Where it would go if it was let go now.
void DrawPreview(const ImGuiWindow* window, const ImRect& area, bool still) {
    static Zone sShown = Zone::None;
    if (window == nullptr || sZone == Zone::None) {
        sShown = Zone::None;
        return;
    }
    if (sZone != sShown) {
        sPreviewFrom = sShown == Zone::None ? Rect(window) : sPreviewNow;
        sPreview = still ? 1.0f : 0.0f;
        sShown = sZone;
    }
    sPreview = std::min(sPreview + ImGui::GetIO().DeltaTime / kSnapSeconds, 1.0f);
    const ImRect shown = sPreviewNow = Between(sPreviewFrom, ZoneRect(sZone, area), Ease(sPreview));
    const float gap = 4.0f, rounding = ImGui::GetStyle().WindowRounding;
    ImDrawList* list = ImGui::GetForegroundDrawList(ImGui::GetMainViewport());
    list->AddRectFilled(shown.Min + ImVec2(gap, gap), shown.Max - ImVec2(gap, gap), IM_COL32(255, 255, 255, 40), rounding);
    list->AddRect(shown.Min + ImVec2(gap, gap), shown.Max - ImVec2(gap, gap), IM_COL32(0, 0, 0, 150), rounding, 0, 4.0f);
    list->AddRect(shown.Min + ImVec2(gap, gap), shown.Max - ImVec2(gap, gap), IM_COL32(255, 255, 255, 230), rounding, 0, 2.0f);
}

} // namespace

void WindowSnap::Update(bool fullscreen) {
    ImGuiContext& g = *GImGui;
    sFullscreen = fullscreen;
    const ImRect area = Area();
    if (area.GetWidth() < 64.0f || area.GetHeight() < 64.0f) {
        return; // minimised
    }
    const bool still =
        Context::GetRawInstance()->GetConsoleVariables()->GetInteger("gSettings.Menu.ReduceMotion", 0) != 0;
    const bool changed = area.GetSize() != sAreaSize;
    sAreaSize = area.GetSize();
    sSettled = changed ? 0.0f : sSettled + g.IO.DeltaTime;

    ImGuiWindow* moving = g.MovingWindow != nullptr ? g.MovingWindow->RootWindowDockTree : nullptr;
    if (moving != nullptr && (moving->DockNode != nullptr || (moving->Flags & ImGuiWindowFlags_NoMove))) {
        moving = nullptr;
    }
    if (sMoving != 0 && moving == nullptr) {
        // Let go.
        ImGuiWindow* window = ImGui::FindWindowByID(sMoving);
        if (window != nullptr && Ours(window)) {
            State& state = sStates[window->ID];
            if (sZone != Zone::None) {
                state.before = window->SizeFull;
                state.zone = sZone;
                state.known = true;
                Glide(window, state);
            } else if (state.zone == Zone::None) {
                Remember(state, Rect(window), area);
                state.now = Rect(window);
            }
        }
        sZone = Zone::None;
    }
    sMoving = moving != nullptr ? moving->ID : 0;
    if (moving != nullptr) {
        Drag(moving, area);
    }
    // ImGui's own docking takes its turn where nothing snaps.
    g.IO.ConfigDockingWithShift = sZone != Zone::None;
    DrawPreview(moving, area, still);

    for (int i = 0; i < g.Windows.Size; i++) {
        ImGuiWindow* window = g.Windows[i];
        if (window == moving || !Ours(window)) {
            continue;
        }
        State& state = sStates[window->ID];
        if (state.gliding) {
            state.t = still ? 1.0f : state.t + g.IO.DeltaTime / kSnapSeconds;
            Put(window, state, Between(state.from, Share(window, state, area), Ease(state.t)));
            state.gliding = state.t < 1.0f;
        } else if (!state.known) {
            // While the game starts, its own window may still be on its way to its size.
            if (sSettled > kSettleSeconds) {
                Put(window, state, Inside(Rect(window), area, Resizable(window)));
                Remember(state, state.now, area);
            }
        } else if (changed) {
            Put(window, state, Share(window, state, area));
        } else if (!g.IO.MouseDown[0] && !window->Collapsed && !Same(Rect(window), state.now)) {
            // Resized by the player, or by itself.
            state.zone = Zone::None;
            Put(window, state, Inside(Rect(window), area, Resizable(window)));
            Remember(state, state.now, area);
        }
    }
}

void WindowSnap::KeepInGame(const char* name) {
    ImGuiContext& g = *GImGui;
    const ImGuiWindow* window = ImGui::FindWindowByName(name);
    if (!(g.IO.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) || window == nullptr || window->DockNode != nullptr) {
        return;
    }
    ImGuiViewport* main = ImGui::GetMainViewport();
    const bool moving = g.MovingWindow != nullptr && g.MovingWindow->RootWindowDockTree == window;
    const ImRect whole(main->Pos, main->Pos + main->Size);
    // Full screen, what lies over the game belongs to it.
    const bool over = window->Viewport == main || (sFullscreen && whole.Contains(Rect(window).GetCenter()));
    if (moving ? MouseInGame() : over) {
        ImGui::SetNextWindowViewport(main->ID);
    }
}

} // namespace Ship
