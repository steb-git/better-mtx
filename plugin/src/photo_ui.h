#pragma once
#include <d3d9.h>

#include <string>
#include <vector>

// Photo mode overlay (photo_ui.cpp): the settings panel, the button hints along the bottom and short messages,
// drawn with GDI+ into textures and put on screen after the game's own 2D drawing (DrawAllHook).
enum class PromptStyle { Keyboard, Xbox, PlayStation };

struct PhotoUiRow {
    std::string name, value;
    bool header = false;     // a section title ("Camera", "Lens", "Filters"), not selectable
};

// A hint: button icons/keys, then the label ("Take Photo"). Buttons: "A" "B" "X" "Y" "LB" "RB" "LT" "RT" "LS" "RS"
// "DPAD_UD" "DPAD_LR" "L3" "R3" (drawn as the controller's own symbols) or a key name in keyboard style.
struct PhotoUiHint {
    std::vector<std::string> buttons;
    std::string label;
};

struct PhotoUiState {
    bool panel = true;                 // the settings panel and the hints (Hide hides both)
    std::vector<std::string> tabs;     // section names; the panel shows the rows of tabs[tab]
    int tab = 0;
    int selected = 0;                  // index into rows
    std::vector<PhotoUiRow> rows;
    std::vector<PhotoUiHint> hints;
    PromptStyle style = PromptStyle::Xbox;
    std::string message;               // short line at the top ("Photo saved")
    float messageAlpha = 0;            // 0..1
    float flash = 0;                   // shutter flash over everything, 0..1
};

// Draws the overlay; call on the render thread inside the frame (after the game's 2D drawing).
void PhotoUiDraw(IDirect3DDevice9* dev, const PhotoUiState& s);
// Frees the textures (device reset / photo mode left).
void PhotoUiRelease();
