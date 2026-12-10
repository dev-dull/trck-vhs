# trck-vhs for DaVinci Resolve: an OpenFX transition (macOS, Metal).
#
#   make            build build/TrckVhs.ofx.bundle and build/vhs_cli
#   make test       check the model: ends untouched, repeatable, CPU against Metal
#   make preview    render a contact sheet and a clip of the whole transition
#   sudo make install     copy the bundle to /Library/OFX/Plugins
#   sudo make uninstall   remove it again
#
# The OpenFX headers and C++ wrapper are the ones Resolve installs. Their path
# has spaces in it, which make cannot abide, so they are copied into build/.

SDK        ?= /Library/Application Support/Blackmagic Design/DaVinci Resolve/Developer/OpenFX
OFX_DIR    ?= /Library/OFX/Plugins
PYTHON     ?= ../psudo-crt/venv/bin/python

B          := build
BUNDLE     := $(B)/TrckVhs.ofx.bundle
# written only once the bundle is linked and signed
SIGNED     := $(B)/.bundle-signed
ARCH       ?= -arch arm64
CXX        := clang++
CXXFLAGS   := -std=c++17 -O2 -Wall -fvisibility=hidden $(ARCH) -mmacosx-version-min=12.0
SDKFLAGS   := -I$(B)/sdk/OpenFX-1.4/include -I$(B)/sdk/Support/include -Wno-deprecated-declarations
FRAMEWORKS := -framework Metal -framework Foundation

SUPPORT    := ofxsCore ofxsImageEffect ofxsInteract ofxsLog ofxsMultiThread \
              ofxsParams ofxsProperty ofxsPropertyValidation
SUPPORT_O  := $(SUPPORT:%=$(B)/sdk-%.o)
CORE_H     := src/VhsCore.h src/VhsSettings.h src/VhsCpu.h src/MetalKernels.h

.PHONY: all test preview install uninstall clean
all: $(SIGNED) $(B)/vhs_cli

# ---------------------------------------------------------------- shared parts

$(B)/.dir:
	mkdir -p $(B)
	touch $@

# the kernel source, embedded: the model header followed by the kernel
$(B)/VhsMetalSource.h: src/VhsCore.h src/VhsKernels.metal | $(B)/.dir
	cat src/VhsCore.h src/VhsKernels.metal > $(B)/kVhsMetalSource
	cd $(B) && xxd -i kVhsMetalSource > VhsMetalSource.h

$(B)/MetalKernels.o: src/MetalKernels.mm $(B)/VhsMetalSource.h $(CORE_H)
	$(CXX) $(CXXFLAGS) -fobjc-arc -I$(B) -c $< -o $@

# -------------------------------------------------------- the command-line tool

$(B)/vhs_cli: tools/vhs_cli.cpp $(B)/MetalKernels.o $(CORE_H)
	$(CXX) $(CXXFLAGS) -DVHS_WITH_METAL tools/vhs_cli.cpp $(B)/MetalKernels.o $(FRAMEWORKS) -o $@

test: $(B)/vhs_cli
	$(PYTHON) tools/check.py

preview: $(B)/vhs_cli
	$(PYTHON) tools/preview.py

# ------------------------------------------------------------------ the plugin

$(B)/sdk/.copied: | $(B)/.dir
	@test -d "$(SDK)" || { echo "OpenFX SDK not found at: $(SDK)"; exit 1; }
	mkdir -p $(B)/sdk
	cp -R "$(SDK)/OpenFX-1.4" "$(SDK)/Support" $(B)/sdk/
	touch $@

$(B)/sdk-%.o: $(B)/sdk/.copied
	$(CXX) $(CXXFLAGS) $(SDKFLAGS) -w -c $(B)/sdk/Support/Library/$*.cpp -o $@

$(B)/TrckVhsPlugin.o: src/TrckVhsPlugin.cpp src/TrckVhsPlugin.h $(CORE_H) $(B)/sdk/.copied
	$(CXX) $(CXXFLAGS) $(SDKFLAGS) -c $< -o $@

# The bundle is a directory, which make would count as up to date even after
# a failed link left it half built. The stamp is what says it is finished: it
# goes first and comes back last, so install never copies a broken bundle.
$(SIGNED): $(B)/TrckVhsPlugin.o $(B)/MetalKernels.o $(SUPPORT_O) src/Info.plist Makefile
	rm -f $(SIGNED)
	rm -rf $(BUNDLE)
	mkdir -p $(BUNDLE)/Contents/MacOS
	$(CXX) -bundle $(ARCH) -fvisibility=hidden -mmacosx-version-min=12.0 \
	    $(B)/TrckVhsPlugin.o $(B)/MetalKernels.o $(SUPPORT_O) $(FRAMEWORKS) \
	    -o $(BUNDLE)/Contents/MacOS/TrckVhs.ofx
	cp src/Info.plist $(BUNDLE)/Contents/Info.plist
	codesign --force --sign - $(BUNDLE)
	touch $(SIGNED)

# Refuses to replace a bundle that is already installed unless told to.
install: $(SIGNED)
	@if [ -e "$(OFX_DIR)/TrckVhs.ofx.bundle" ] && [ "$(FORCE)" != "1" ]; then \
	    echo "$(OFX_DIR)/TrckVhs.ofx.bundle already exists; rerun with FORCE=1 to replace it"; \
	    exit 1; \
	fi
	mkdir -p "$(OFX_DIR)"
	rm -rf "$(OFX_DIR)/TrckVhs.ofx.bundle"
	cp -R $(BUNDLE) "$(OFX_DIR)/"
	@echo "installed. Restart Resolve to pick it up."

uninstall:
	rm -rf "$(OFX_DIR)/TrckVhs.ofx.bundle"

clean:
	rm -rf $(B)
