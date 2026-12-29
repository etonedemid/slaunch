#---------------------------------------------------------------------------------
# sLaunch - Top-level Makefile
# Builds all components and produces the full SD card layout under SdOut/
#
# Requirements:
#   devkitPro + devkitA64 + libnx
#   Atmosphere AtmosphereLibs (for ldrShellAtmosphereRegisterExternalCode)
#   switch-curl, switch-mbedtls (for sInstaller)
#
# Usage:
#   make                    - build everything
#   make ssystem            - backend system applet only
#   make smenu              - text UI applet only
#   make sinstaller         - installer NRO only
#   make nxlink             - build installer + send via nxlink
#   make nxlink SWITCH_IP=x - same but to a specific IP
#   make clean              - remove all build artifacts
#   make package            - zip SdOut/ into slaunch.zip
#
# Install devkitPro packages:
#   dkp-pacman -S devkitA64 libnx switch-tools switch-curl switch-mbedtls
#---------------------------------------------------------------------------------

.PHONY: all ssystem smenu sinstaller hbloader nxlink clean package package-qext assets

# Order matters: sInstaller bundles SdOut/ into its romfs, so everything that
# stages files there (including hbloader -> assets) must run before it. Listing
# them in order here is not enough - under `make -j` the prerequisites of `all`
# run at the same time, which staged the installer's payload out of a half-built
# SdOut and produced an installer with no daemon and no menu in it. The real
# dependencies are declared below, next to the targets themselves.
all: ssystem smenu hbloader assets sinstaller
	@echo ""
	@echo "=== sLaunch build complete ==="
	@echo "SD card layout ready in SdOut/"
	@echo ""
	@echo "  SdOut/atmosphere/contents/0100000000001000/exefs/{main,main.npdm}  <- sSystem daemon (qlaunch)"
	@echo "  SdOut/slaunch/bin/sMenu/{main,main.npdm}                           <- sMenu SDL applet (via ECS)"
	@echo "  SdOut/slaunch/fonts/                                               <- bundled fonts"
	@echo "  SdOut/switch/sInstaller/sInstaller.nro                             <- installer homebrew"
	@echo ""

# Copy bundled assets (fonts + a themes folder for user wallpapers) into the
# SD layout so they land at sdmc:/slaunch/... on the device.
# hbloader first: its NSO is one of the things copied into SdOut below.
assets: hbloader
	@echo "--- Staging assets ---"
	@mkdir -p SdOut/slaunch/fonts SdOut/slaunch/themes SdOut/slaunch/bin/hbloader SdOut/slaunch/bin/hbloader_app SdOut/slaunch/widgets SdOut/slaunch/lang
	@cp -f assets/fonts/*.ttf SdOut/slaunch/fonts/ 2>/dev/null || true
	@cp -f assets/fonts/*.otf SdOut/slaunch/fonts/ 2>/dev/null || true
	@# .ttc: the bundled Noto Sans CJK collection (Japanese/Korean/Chinese).
	@cp -f assets/fonts/*.ttc SdOut/slaunch/fonts/ 2>/dev/null || true
	@cp -f assets/fonts/LICENSE-OFL.txt assets/fonts/ATTRIBUTION.md SdOut/slaunch/fonts/ 2>/dev/null || true
	@# The Metro layout's typeface, in a subfolder so the Fonts screen does not list it.
	@mkdir -p SdOut/slaunch/fonts/metro
	@cp -f assets/fonts/metro/*.ttf assets/fonts/metro/LICENSE-Selawik.txt SdOut/slaunch/fonts/metro/
	@mkdir -p SdOut/slaunch/icons_custom/homebrew
	@cp -f assets/icons_custom/README-homebrew.txt SdOut/slaunch/icons_custom/homebrew/README.txt
	@mkdir -p SdOut/slaunch/mii
	@cp -f assets/mii/MiiBody.dat assets/mii/anims.bin SdOut/slaunch/mii/
	@# Default Lua widgets. example.lua is reference-only, so it is not shipped.
	@# All ship disabled by default (Theming > Widgets turns them on).
	@cp -f assets/widgets/weather.lua assets/widgets/auroracross.lua \
	       assets/widgets/clock.lua assets/widgets/calendar.lua \
	       assets/widgets/crypto.lua assets/widgets/countdown.lua \
	       assets/widgets/quote.lua SdOut/slaunch/widgets/ 2>/dev/null || true
	@# Locale template for translators (English is built in; no file = English).
	@cp -f assets/lang/*.txt SdOut/slaunch/lang/ 2>/dev/null || true
	@# Screenshots of each layout, for the setup wizard's layout gallery.
	@mkdir -p SdOut/slaunch/previews
	@cp -f assets/previews/*.jpg SdOut/slaunch/previews/ 2>/dev/null || true
	@mkdir -p SdOut/slaunch/skins/blades SdOut/slaunch/skins/nxe
	@cp -f assets/skins/README.txt SdOut/slaunch/skins/
	@cp -rf assets/skins/nxe/dashboard SdOut/slaunch/skins/nxe/
	@# Background shader files, with the console's compiled copies (bg-shader.py).
	@mkdir -p SdOut/slaunch/shaders
	@cp -f assets/shaders/*.frag assets/shaders/README.txt SdOut/slaunch/shaders/
	@python3 projects/sMenu/scripts/bg-shader.py -o SdOut/slaunch/shaders assets/shaders/*.frag >/dev/null
	@# The Blades layout's baked blades and lighting (scripts/gen-blades-art.py).
	@mkdir -p SdOut/slaunch/ui/blades
	@cp -f assets/UI/blades/*.png SdOut/slaunch/ui/blades/
	@# ...and NXE's (scripts/gen-nxe-art.py).
	@mkdir -p SdOut/slaunch/ui/nxe
	@cp -f assets/UI/nxe/*.png SdOut/slaunch/ui/nxe/
	@# The Entropy layout's letters, icons, wallpapers and themes (scripts/gen-entropy-art.py).
	@mkdir -p SdOut/slaunch/entropy
	@cp -rf assets/entropy/* SdOut/slaunch/entropy/
	@# Black/white icons for the system menu entries (List + Grid modes).
	@mkdir -p SdOut/slaunch/icons
	@cp -f assets/theming.png assets/controllers.png assets/album.png assets/user.png \
	       assets/browser.png assets/discord.png assets/mii.png assets/settings.png assets/power.png \
	       assets/homebrewmenu.png assets/random.png assets/games.png \
	       assets/filemanager.png assets/fm_folder.png \
	       SdOut/slaunch/icons/ 2>/dev/null || true
	@# Button-prompt glyphs (Xelu pack, see assets/icons/buttons/ATTRIBUTION.md)
	@# for every hint bar's A/B/X/Y/L/R/+/-/D-pad/stick icons.
	@mkdir -p SdOut/slaunch/icons/buttons
	@cp -f assets/icons/buttons/*.png SdOut/slaunch/icons/buttons/ 2>/dev/null || true
	@# Bundled icon packs (Theming > Appearance > Icon pack). Each subfolder of
	@# assets/icon_packs is one pack; only the PNGs ship, the source vectors and
	@# attribution stay in the repo. Users can drop their own packs alongside.
	@for pack in assets/icon_packs/*/; do \
	    [ -d "$$pack" ] || continue; \
	    name=$$(basename "$$pack"); \
	    mkdir -p "SdOut/slaunch/icon_packs/$$name"; \
	    cp -f "$$pack"*.png "SdOut/slaunch/icon_packs/$$name/" 2>/dev/null || true; \
	done
	@# nx-hbloader exefs served via ECS for the Homebrew menu (loads hbmenu.nro).
	@# Applet variant (application_type=2) runs homebrew as a library applet.
	@cp -f assets/hbloader/main assets/hbloader/main.npdm SdOut/slaunch/bin/hbloader/ 2>/dev/null || true
	@# The qext build's stand-in for atmosphere/hbl.nsp during an applet launch.
	@cp -f projects/hbloader/hbl.nsp SdOut/slaunch/bin/hbloader/
	@# Roots for Discord, for hosts the console's own store refuses.
	@mkdir -p SdOut/slaunch/certs
	@cp -f assets/certs/*.pem SdOut/slaunch/certs/
	@# Application variant: same loader, npdm with application_type=1 so the donor
	@# process is a real application (am grants an application proxy -> full RAM).
	@cp -f assets/hbloader/main SdOut/slaunch/bin/hbloader_app/main 2>/dev/null || true
	@cp -f assets/hbloader/main_app.npdm SdOut/slaunch/bin/hbloader_app/main.npdm 2>/dev/null || true
	@# Background music tracks + UI sound effects (welcome / page turn).
	@mkdir -p SdOut/slaunch/music SdOut/slaunch/sounds SdOut/slaunch/sounds/notifications
	@cp -f assets/music/*.mp3 assets/music/*.ogg assets/music/*.flac SdOut/slaunch/music/ 2>/dev/null || true
	@cp -f assets/UI/*.wav SdOut/slaunch/sounds/ 2>/dev/null || true
	@# Box wrap for the coverflow. Fetched cover art lands in this directory too,
	@# but that is written at runtime and never staged from here.
	@mkdir -p SdOut/slaunch/covers
	@cp -f assets/covers/*.png SdOut/slaunch/covers/ 2>/dev/null || true
	@# UltraHand convenience package for the external sMenu recovery hook.
	@# UltraHand is optional; this file is inert when UltraHand is not installed.
	@mkdir -p "SdOut/switch/.packages/sLaunch Control"
	@cp -f assets/ultrahand/slaunch-control/package.ini "SdOut/switch/.packages/sLaunch Control/package.ini"

ssystem:
	@echo "--- Building sSystem ---"
	@$(MAKE) -C projects/sSystem

# The menu ships as the Vulkan (NVK) build; VULKAN=0 gives the OpenGL one.
# sMenu's Makefile writes the Vulkan build beside the GL one (sMenu-vk), so
# it is moved into the slot the daemon serves.
VULKAN ?= 1
smenu:
	@echo "--- Building sMenu ---"
	@$(MAKE) -C projects/sMenu VULKAN=$(VULKAN)
ifeq ($(VULKAN),1)
	@mkdir -p SdOut/slaunch/bin/sMenu
	@cp -f SdOut/slaunch/bin/sMenu-vk/main SdOut/slaunch/bin/sMenu-vk/main.npdm SdOut/slaunch/bin/sMenu/
	@rm -rf SdOut/slaunch/bin/sMenu-vk
endif

# Last, always: it copies the finished SdOut/ into its own romfs.
sinstaller: ssystem smenu hbloader assets
	@echo "--- Building sInstaller ---"
	@$(MAKE) -C projects/sInstaller

# sLaunch's nx-hbloader fork (see projects/hbloader/README.md). The built NSO
# replaces the prebuilt assets/hbloader/main; the npdms there stay as-is.
hbloader:
	@echo "--- Building hbloader fork ---"
	@$(MAKE) -C projects/hbloader
	@cp -f projects/hbloader/hbl.nso assets/hbloader/main

# Send the installer NRO to a running Switch via nxlink.
# The Switch must be on the same network, running the Homebrew Menu
# (or any NRO that calls nxlinkInitialize / accepts nxlink connections).
#
# Usage:
#   make nxlink                         # auto-discover Switch via broadcast
#   make nxlink SWITCH_IP=192.168.1.42  # target a specific IP
nxlink: sinstaller
	@$(MAKE) -C projects/sInstaller nxlink $(if $(SWITCH_IP),SWITCH_IP=$(SWITCH_IP),)

clean:
	@$(MAKE) -C projects/sSystem    clean
	@$(MAKE) -C projects/sMenu      clean VULKAN=$(VULKAN)
	@$(MAKE) -C projects/sInstaller clean
	@$(MAKE) -C projects/hbloader   clean
	@rm -rf SdOut/
	@echo "Cleaned."

package: all
	@echo "--- Packaging release ---"
	@rm -f slaunch.zip
	@cd SdOut && zip -r ../slaunch.zip .
	@echo "Created slaunch.zip"
	@ls -lh slaunch.zip

# The qlaunch-ext build, which is what ships. scripts/build-qext.sh stages SdOut-qext/;
# the installer goes in last, carrying that as its payload. Copied over an old sSystem
# install this replaces it.
package-qext: all
	@sh scripts/build-qext.sh
	@$(MAKE) -C projects/sInstaller SDOUT=../../SdOut-qext
	@sh scripts/qext/test_upgrade.sh
	@rm -f slaunch-v$(RELEASE)-sd.zip
	@cd SdOut-qext && zip -qr ../slaunch-v$(RELEASE)-sd.zip .
	@ls -lh slaunch-v$(RELEASE)-sd.zip

RELEASE := $(shell sed -n 's/^APP_VERSION := //p' projects/sMenu/Makefile)
