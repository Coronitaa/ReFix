// Settings > BLU: membership status, buying and activating; plus the "members only" badge of the pickers.
#pragma once
#include "../imgui/imgui.h"

namespace refix::overlay {

void RequestBlu();                 // a locked choice was clicked: Settings switches to the BLU section
bool TakeBluRequest();
void DrawBluBadge(ImDrawList* dl, ImVec2 topRight);
bool DrawBluSection();             // true when the player asked to open the store page

} // namespace refix::overlay
