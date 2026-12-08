# luasim build: ONE set of sources for the native CLI and the WebAssembly module (Node + browser).
#
#   make -C app-sdk/tools/luasim native -j8   -> .build/native/luasim          (g++ / clang++, Linux or WSL)
#   make -C app-sdk/tools/luasim wasm -j8     -> .build/wasm/luasim-core.{mjs,wasm}  (emsdk: source emsdk_env.sh)
#   make -C app-sdk/tools/luasim dist -j8     -> wasm, then copied into app-sdk/tools/luasim-wasm/dist/
#
# Sources: lib/BoboLua (runtime + Lua 5.5.1), src/apps/lua/LuaGfxCanvas, lib/GfxRenderer (primitives and glyph
# blitter, via gen_sources.py), lib/EpdFont/TtfEpdFont + FreeInkFont/FreeType, the board's UI font sizes
# (SimRenderer.cpp), sim_core.cpp, check_core.cpp + checker/*.lua. Nothing is installed; outputs stay in .build/.
HERE := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
ROOT := $(abspath $(HERE)/../../..)
BUILD ?= $(HERE)/.build
GEN := $(BUILD)/gen
PYTHON ?= python3
# Build the checker and simulator for the API implemented by this source tree.
CHECK_SCHEMA := lua-api.json
VMROOT := $(ROOT)/lib/BoboLua
SIMDEFS := -DLS_API8
FONT_LIB := $(ROOT)/freeink-sdk/libs/font/FreeInkFont
DIST := $(ROOT)/app-sdk/tools/luasim-wasm/dist

LUA_SKIP := lua.c luac.c linit.c liolib.c loslib.c loadlib.c ldblib.c lcorolib.c
LUA_SRC := $(filter-out $(addprefix $(ROOT)/lib/BoboLua/lua/,$(LUA_SKIP)),$(wildcard $(ROOT)/lib/BoboLua/lua/*.c))
C_SRC := $(LUA_SRC) $(wildcard $(FONT_LIB)/src/freetype/*.c) $(FONT_LIB)/src/FontAlloc.c
CXX_SRC := $(wildcard $(addprefix $(FONT_LIB)/src/,FtFont.cpp Gsub.cpp Gpos.cpp TtfFont.cpp)) \
  $(ROOT)/src/apps/lua/LuaGfxCanvas.cpp $(ROOT)/lib/EpdFont/EpdFont.cpp $(ROOT)/lib/EpdFont/EpdFontFamily.cpp \
  $(ROOT)/lib/EpdFont/TtfEpdFont.cpp $(ROOT)/lib/Utf8/Utf8.cpp \
  $(HERE)/SimRenderer.cpp $(HERE)/sim_core.cpp $(HERE)/png1.cpp $(HERE)/check_core.cpp $(HERE)/canvas_plus.cpp

INC := $(GEN)/stubs $(GEN)/gfx $(GEN)/check $(HERE) $(ROOT)/src $(ROOT)/lib/EpdFont $(ROOT)/lib/Utf8 $(GEN)/Memory \
  $(VMROOT)/include $(ROOT)/lib/BoboLua/lua $(VMROOT)/src \
  $(ROOT)/freeink-sdk/libs/assets/Icons/include $(ROOT)/freeink-sdk/libs/ui/FreeInkUI/include \
  $(FONT_LIB)/include $(FONT_LIB)/third_party/freetype/include $(FONT_LIB)/third_party/stb
DEFS := $(SIMDEFS) -DFREEINK_DEVICE_METALIO_EINK4PLUS=0 -DSIMULATOR -DBOARD_HAS_PSRAM -DFREEINK_FONT_ENABLE_AUTOHINT=1 \
  -DLUAI_MAXCCALLS=120
CFLAGS_ALL := -w -MMD -MP $(DEFS) $(addprefix -I,$(INC))
CXXFLAGS_ALL := -std=c++20 -fno-exceptions -fno-rtti -w -MMD -MP $(DEFS) $(addprefix -I,$(INC))
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
VM_HOOKS := -include $(HERE)/sim_vm_hooks.h

rel = $(patsubst $(ROOT)/%,%,$(1))
VM_NAMES := LuaApi LuaStore LuaVm
objs = $(foreach s,$(C_SRC) $(CXX_SRC),$(BUILD)/$(1)/obj/$(call rel,$(s)).o) $(addprefix $(BUILD)/$(1)/obj/selected-vm/,$(addsuffix .cpp.o,$(VM_NAMES)))

# ---- generated sources
GEN_STAMP := $(GEN)/.stamp
ASSETS := $(GEN)/check/check_assets.inc
$(GEN_STAMP): $(HERE)/gen_sources.py $(wildcard $(ROOT)/lib/GfxRenderer/*) $(ROOT)/lib/Memory/Memory.h
	$(PYTHON) $(HERE)/gen_sources.py $(ROOT) $(GEN)
$(ASSETS): $(HERE)/gen_sources.py $(wildcard $(HERE)/checker/*.lua) $(ROOT)/app-sdk/ai/$(CHECK_SCHEMA) \
           $(wildcard $(ROOT)/app-sdk/ai/font-base-glyphs.txt $(ROOT)/app-sdk/ai/font-system-coverage.txt)
	$(PYTHON) $(HERE)/gen_sources.py $(ROOT) $(GEN) assets $(CHECK_SCHEMA)

# ---- native
NCC ?= gcc
NCXX ?= g++
NOPT ?= -O2 -g
N_OBJS := $(call objs,native) $(BUILD)/native/obj/app-sdk/tools/luasim/sim_main.cpp.o
$(BUILD)/native/obj/%.c.o: $(ROOT)/%.c | $(GEN_STAMP) $(ASSETS)
	@mkdir -p $(dir $@)
	$(NCC) $(NOPT) $(CFLAGS_ALL) -c $< -o $@
$(BUILD)/native/obj/selected-vm/%.cpp.o: $(VMROOT)/src/%.cpp | $(GEN_STAMP) $(ASSETS)
	@mkdir -p $(dir $@)
	$(NCXX) $(NOPT) $(CXXFLAGS_ALL) $(if $(findstring LuaVm,$<),$(VM_HOOKS)) -c $< -o $@
$(BUILD)/native/obj/%.cpp.o: $(ROOT)/%.cpp | $(GEN_STAMP) $(ASSETS)
	@mkdir -p $(dir $@)
	$(NCXX) $(NOPT) $(CXXFLAGS_ALL) $(if $(findstring BoboLua/src/LuaVm,$<),$(VM_HOOKS)) -c $< -o $@
$(BUILD)/native/luasim: $(N_OBJS)
	$(NCXX) $^ -o $@
native: $(BUILD)/native/luasim

# ---- host Lua 5.5 interpreter from the firmware's own sources (runs app-sdk/luakit/run_tests.lua)
$(BUILD)/native/lua: $(filter-out $(ROOT)/lib/BoboLua/lua/luac.c,$(wildcard $(ROOT)/lib/BoboLua/lua/*.c))
	@mkdir -p $(dir $@)
	$(NCC) -O2 -w -DLUA_USE_LINUX $^ -o $@ -lm -ldl
hostlua: $(BUILD)/native/lua

# ---- WebAssembly (emcc / em++ from emsdk_env.sh)
WOPT ?= -O2
WFLAGS := -sSUPPORT_LONGJMP=wasm
W_OBJS := $(call objs,wasm) $(BUILD)/wasm/obj/app-sdk/tools/luasim/sim_wasm.cpp.o
W_EXPORTS := _malloc,_free,_ls_boards,_ls_set_system_font,_ls_new,_ls_free,_ls_set_app,_ls_start,_ls_command,_ls_stop,_ls_summary,_ls_width,_ls_height,_ls_serial,_ls_frame,_ls_png,_ls_files,_ls_put_file,_ls_check
W_LINK := -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createLuaSimCore -sENVIRONMENT=web,worker,node \
  -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=33554432 -sSTACK_SIZE=1048576 -sFILESYSTEM=0 \
  -sEXPORTED_FUNCTIONS=$(W_EXPORTS) -sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToUTF8,lengthBytesUTF8,HEAPU8,getValue \
  -sINCOMING_MODULE_JS_API=wasmBinary,locateFile,print,printErr
$(BUILD)/wasm/obj/%.c.o: $(ROOT)/%.c | $(GEN_STAMP) $(ASSETS)
	@mkdir -p $(dir $@)
	emcc $(WOPT) $(WFLAGS) $(CFLAGS_ALL) -c $< -o $@
$(BUILD)/wasm/obj/selected-vm/%.cpp.o: $(VMROOT)/src/%.cpp | $(GEN_STAMP) $(ASSETS)
	@mkdir -p $(dir $@)
	em++ $(WOPT) $(WFLAGS) $(CXXFLAGS_ALL) $(if $(findstring LuaVm,$<),$(VM_HOOKS)) -c $< -o $@
$(BUILD)/wasm/obj/%.cpp.o: $(ROOT)/%.cpp | $(GEN_STAMP) $(ASSETS)
	@mkdir -p $(dir $@)
	em++ $(WOPT) $(WFLAGS) $(CXXFLAGS_ALL) $(if $(findstring BoboLua/src/LuaVm,$<),$(VM_HOOKS)) -c $< -o $@
$(BUILD)/wasm/luasim-core.mjs: $(W_OBJS)
	em++ $(WOPT) $(WFLAGS) $(W_LINK) $^ -o $@
wasm: $(BUILD)/wasm/luasim-core.mjs

WASM_SRC := $(ROOT)/app-sdk/tools/luasim-wasm/src
dist: wasm
	mkdir -p $(DIST)
	cp $(BUILD)/wasm/luasim-core.mjs $(BUILD)/wasm/luasim-core.wasm $(DIST)/
	for f in $(WASM_SRC)/*.mjs $(WASM_SRC)/*.html; do tr -d '\r' < $$f > $(DIST)/$$(basename $$f); done
	tr -d '\r' < $(ROOT)/app-sdk/luakit/kit.lua > $(DIST)/kit.lua
	cp $(ROOT)/assets/fonts/BoBoSerifSC-Base.ttf $(DIST)/BoBoSerifSC-Base.ttf
	tr -d '\r' < $(ROOT)/assets/fonts/OFL.txt > $(DIST)/OFL-BoBoSerifSC.txt
	tr -d '\r' < $(ROOT)/lib/BoboLua/lua/LICENSE > $(DIST)/LICENSE-Lua.txt
	cd $(DIST) && sha256sum luasim-core.wasm luasim-core.mjs luasim.mjs kit.lua BoBoSerifSC-Base.ttf > SHA256SUMS

# The check assets are order-only above (a changed checker.lua must still rebuild check_core):
$(BUILD)/native/obj/app-sdk/tools/luasim/check_core.cpp.o $(BUILD)/wasm/obj/app-sdk/tools/luasim/check_core.cpp.o: $(ASSETS)

clean:
	rm -rf $(BUILD)

.PHONY: native wasm dist clean
