# Link the production native runtime into an isolated SDL input harness.
# Only host window/cursor APIs are replaced; no display or game is required.
# Route just the mocked functions through the harness, including with static SDL.
MOUSE_MOCKS := SDL_GetWindowTitle SDL_GetWindowMouseRect \
    SDL_CreateColorCursor SDL_CreateRenderer SDL_WarpMouseInWindow SDL_SetWindowTitle \
    SDL_ShowCursor SDL_HideCursor SDL_SetCursor SDL_GetDefaultCursor SDL_CreateSystemCursor \
    SDL_DestroyCursor SDL_SetWindowRelativeMouseMode SDL_GetWindowRelativeMouseMode \
    SDL_GetMouseState SDL_GetKeyboardFocus SDL_GetWindowFromID SDL_GetWindowID \
    SDL_GetWindowSize SDL_SetWindowMouseRect SDL_GetWindowMouseGrab SDL_SetWindowMouseGrab
.PHONY: native-input-test
native-input-test: INCLUDES := -I../../include -I../../platform/sdl -I../../lib/asmjit -I../../lib/glew/include -I../../lib/imgui -I../../lib/simde -I../../lib/pugixml/src -I../../lib/zlib -I../../lib/zlib/contrib/minizip
native-input-test: $(ALL)
	@$(or $(OBJCOPY),objcopy) --redefine-sym main=boxedwineOriginalMain $(BUILD_DIR)/$(PROJDIR)/platform/sdl/knativesystem.cpp.o $(BUILD_DIR)/mouse-test-system.o
	@$(CXX) $(CPPFLAGS) -UNDEBUG ../../tools/testing/input/test_mouse_capture.cpp $(filter-out %/knativesystem.cpp.o,$(ALL)) $(BUILD_DIR)/mouse-test-system.o -o $(BUILD_DIR)/test-mouse-capture $(LDFLAGS) $(MOUSE_MOCKS:%=-Wl,--wrap=%)
	@$(BUILD_DIR)/test-mouse-capture
