# mkxp-z NX: links the mkxp-z libretro core (built by build.sh into
# ../build-switch2) with the frontend in this folder, into an NRO for kaiHEN.
.SUFFIXES:
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif
TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libounce/switch2_rules
NAND_GUARD	?=	$(HOME)/kaihen-ports/tools/nand-guard.sh

APP_TITLE	:=	mkxp-z NX
APP_AUTHOR	:=	mkxp-z, port Switch 2
APP_VERSION	:=	0.1.0

CORE_BUILD	?=	$(TOPDIR)/../build-switch2
CORE_LIB	:=	$(CORE_BUILD)/mkxp-z_libretro.a
LIBRETRO_H	?=	$(TOPDIR)/../subprojects/libretro-common/include

TARGET		:=	mkxp-z-nx
BUILD		:=	build

ARCH	:=	$(SWITCH2_CPU) -mtp=soft -fPIE
CFLAGS	:=	-g -Wall -O2 -ffunction-sections -fdata-sections $(ARCH) $(CPPFLAGS) \
		-I$(LIBRETRO_H) -I$(PORTLIBS)/include -I$(LIBNX)/include
LDFLAGS	=	-specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,-Map,$(BUILD)/$(TARGET).map -Wl,--gc-sections \
		-Wl,--wrap=abort \
		-Wl,--wrap=open -Wl,--wrap=read -Wl,--wrap=lseek -Wl,--wrap=close \
		-Wl,--wrap=PHYSFS_openRead -Wl,--wrap=PHYSFS_readBytes -Wl,--wrap=PHYSFS_close

LIBS	:=	-Wl,--whole-archive $(CORE_LIB) -Wl,--no-whole-archive \
		$(OVERLAY_LIBPATHS) -L$(PORTLIBS)/lib -L$(LIBNX)/lib \
		-lSDL2_ttf -lSDL2 -lfreetype -lharfbuzz -lpng16 -lbz2 -lz \
		-lEGL -lGLESv2 -lglapi -ldrm_nouveau \
		-lstdc++ -lm -lnx

.PHONY: all clean

all: $(TARGET).nro

$(BUILD):
	@mkdir -p $@

# nx_trace.rb, the trace preload script, as a C array (frontend_trace = on).
$(BUILD)/nx_trace_rb.h: nx_trace.rb | $(BUILD)
	cd $(dir $<) && xxd -i $(notdir $<) > $(abspath $@)

# nx_compat.rb, the Ruby 1.8 compatibility preload (frontend_compat = on).
$(BUILD)/nx_compat_rb.h: nx_compat.rb | $(BUILD)
	cd $(dir $<) && xxd -i $(notdir $<) > $(abspath $@)

# nx_profile.rb, per-frame Ruby timings (frontend_profile = on).
$(BUILD)/nx_profile_rb.h: nx_profile.rb | $(BUILD)
	cd $(dir $<) && xxd -i $(notdir $<) > $(abspath $@)

$(BUILD)/frontend.o: frontend.c iobuf.h $(BUILD)/nx_trace_rb.h $(BUILD)/nx_compat_rb.h $(BUILD)/nx_profile_rb.h | $(BUILD)
	$(CC) $(CFLAGS) -I$(BUILD) -c $< -o $@

$(BUILD)/iobuf.o: iobuf.c iobuf.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(TARGET).elf: $(BUILD)/frontend.o $(BUILD)/iobuf.o $(CORE_LIB)
	$(CXX) $(LDFLAGS) $(BUILD)/frontend.o $(BUILD)/iobuf.o $(LIBS) -o $@

$(BUILD)/control.nacp: | $(BUILD)
	nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(TARGET).elf $(BUILD)/control.nacp
	@$(NAND_GUARD) $<
	elf2nro $< $@ --nacp=$(BUILD)/control.nacp --icon=$(LIBNX)/default_icon.jpg

clean:
	rm -rf $(BUILD) $(TARGET).elf $(TARGET).nro
