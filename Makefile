CXX := x86_64-w64-mingw32-g++
BUILD := build
CPPFLAGS := -Ivendor -Iimgui -Iimgui/backends -DIMGUI_ENABLE_TEST_ENGINE
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Werror -Wno-unknown-pragmas -MMD -MP
SOURCES := native_ui.cpp native_render.cpp native_actions.cpp population_view.cpp economy_view.cpp \
          construction_actions.cpp sidebar_actions.cpp system_actions.cpp network_view.cpp building_editor_view.cpp \
          building_editor_parts.cpp building_editor_connections.cpp building_editor_construction.cpp \
          building_editor_export.cpp building_editor_effects.cpp building_editor_misc.cpp \
          building_editor_resources.cpp \
          building_editor_project_delete.cpp building_editor_project_new.cpp \
          notifications_view.cpp offices_view.cpp replacement_view.cpp map_view.cpp \
          building_placement.cpp infrastructure_placement.cpp hud_stats.cpp building_controls.cpp building_instruments.cpp \
          building_logistics.cpp ui_profile.cpp dialog_view.cpp loading_view.cpp review_capture.cpp \
          hud_extras.cpp quick_tools.cpp object_view.cpp vehicle_instruments.cpp building_services.cpp construction_catalogue.cpp \
          progression_view.cpp progression_views.cpp title_settings.cpp new_game_view.cpp terrain_editor_view.cpp traffic_view.cpp \
          imgui/imgui.cpp imgui/imgui_draw.cpp imgui/imgui_tables.cpp imgui/imgui_widgets.cpp \
          imgui/backends/imgui_impl_dx11.cpp
OBJECTS := $(addprefix $(BUILD)/,$(SOURCES:.cpp=.o))

.DEFAULT_GOAL := $(BUILD)/republic_ui.dll

$(OBJECTS): Makefile

$(BUILD)/republic_ui.dll: $(OBJECTS)
	$(CXX) -shared -static -o $@ $^ -ld3d11 -ldxgi -ld3dcompiler -lwindowscodecs -luuid -lole32 -luser32

$(BUILD)/section_example.dll: $(BUILD)/section_example.o
	$(CXX) -shared -static -o $@ $^

$(BUILD)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d) $(BUILD)/section_example.d
