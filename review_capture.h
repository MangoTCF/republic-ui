#pragma once

struct ImVec2;

namespace review {

void initialize(const char* preferencesFile);
void beginFrame();
void endFrame();
void nameItem(const char* label);
void nameHoverRegion(const char* label);
void nameDisplayRegion(const char* group, const char* label, const ImVec2& min, const ImVec2& max);

} // namespace review
