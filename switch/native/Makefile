# mkxp-z NX2 (the native build): links desktop mkxp-z (libmkxp-z-nx.a and its subproject
# libraries, built by build.sh into ../../build-switch2-native) with native
# Ruby + YJIT (ruby-nx's prefix) into an NRO for kaiHEN.
.SUFFIXES:
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitpro")
endif
TOPDIR ?= $(CURDIR)
include $(DEVKITPRO)/libounce/switch2_rules
NAND_GUARD	?=	$(abspath $(CURDIR)/../tools/nand-guard.sh)

APP_TITLE	:=	mkxp-z NX2
APP_AUTHOR	:=	RAMIEL
APP_VERSION	:=	0.2.1

MKXP_BUILD	?=	$(TOPDIR)/../../build-switch2-native
# Ruby + YJIT built by switch/ruby-nx (build-ruby.sh, then install-prefix.sh)
RUBY_NX		?=	$(abspath $(CURDIR)/../ruby-nx/prefix)
TARGET		:=	mkxp-z-nx2
BUILD		:=	build

ARCH	:=	$(SWITCH2_CPU) -mtp=soft -fPIE
LDFLAGS	=	-specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,-Map,$(BUILD)/$(TARGET).map -Wl,--gc-sections \
		-Wl,--wrap=open -Wl,--wrap=read -Wl,--wrap=lseek -Wl,--wrap=close -Wl,--wrap=threadCreate
GLUE	:=	$(BUILD)/nx_glue.o $(BUILD)/nx_gamefs.o $(BUILD)/nx2_sd.o $(BUILD)/iobuf.o $(BUILD)/nx_preload_rb.o
GLUE_CFLAGS	:=	-g -O2 -Wall $(ARCH) -D__SWITCH__ -I$(LIBNX)/include -I$(TOPDIR)/../../subprojects/libretro-common/include \
		-I$(TOPDIR)/../../subprojects/physfs/src -I$(TOPDIR)/..

MKXP_LIBS	:=	$(MKXP_BUILD)/libmkxp-z-nx.a $(MKXP_BUILD)/libmkxp-polyfill.a \
			$(shell find $(MKXP_BUILD)/subprojects -name '*.a' 2>/dev/null | sort)
KAIHEN_JIT	:=	$(PORTLIBS_SWITCH2)/lib/kaihen-jit.o

LIBS	:=	-Wl,--start-group $(GLUE) $(MKXP_LIBS) $(RUBY_NX)/lib/libruby-nx.a $(KAIHEN_JIT) -Wl,--end-group \
		$(OVERLAY_LIBPATHS) -L$(PORTLIBS)/lib -L$(LIBNX)/lib \
		-lSDL2_ttf -lSDL2_image -lpng16 -ljpeg -lwebp -lharfbuzz -lfreetype -lbz2 -lz \
		-lSDL2 -lEGL -lGLESv2 -lglapi -ldrm_nouveau \
		-lstdc++ -lm -lpthread -lnx

.PHONY: all clean

all: $(TARGET).nro

$(BUILD):
	@mkdir -p $@

# nx_glue.c: libretro symbols for the patched subprojects. nx_gamefs.c: the
# game's archive as game:/. iobuf.c (shared with the libretro build): read
# buffering, as PhysFS's zip reader does many small reads.
$(BUILD)/%.o: %.c | $(BUILD)
	$(CC) $(GLUE_CFLAGS) -c $< -o $@

# Preload scripts as C data: nx_compat.rb (Ruby 1.8 fixes, shared with the
# libretro build), nx_keys.rb (the key menu) and the two the libretro core enables by default.
PRELOAD_DIR	:=	$(TOPDIR)/../../scripts/preload
$(BUILD)/nx_preload_rb.c: Makefile ../nx_compat.rb ../nx_trace.rb ../nx_keys.rb ../stdlib/pathname.rb ../stdlib/monitor.rb $(PRELOAD_DIR)/win32_wrap.rb $(PRELOAD_DIR)/kgl2_wrap.rb | $(BUILD)
	(cd .. && xxd -i nx_compat.rb && xxd -i nx_trace.rb && xxd -i nx_keys.rb && xxd -i stdlib/pathname.rb && xxd -i stdlib/monitor.rb; cd $(PRELOAD_DIR) && xxd -i win32_wrap.rb && xxd -i kgl2_wrap.rb) > $(abspath $@)

$(BUILD)/nx_preload_rb.o: $(BUILD)/nx_preload_rb.c
	$(CC) $(GLUE_CFLAGS) -c $< -o $@

$(BUILD)/iobuf.o: ../iobuf.c ../iobuf.h | $(BUILD)
	$(CC) $(GLUE_CFLAGS) -c $< -o $@

$(TARGET).elf: $(GLUE) $(MKXP_LIBS) $(RUBY_NX)/lib/libruby-nx.a | $(BUILD)
	$(CXX) $(LDFLAGS) -Wl,-u,main $(LIBS) -o $@

$(BUILD)/control.nacp: Makefile | $(BUILD)
	nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(TARGET).nro: $(TARGET).elf $(BUILD)/control.nacp icon/icon.jpg
	@$(NAND_GUARD) $<
	elf2nro $< $@ --nacp=$(BUILD)/control.nacp --icon=icon/icon.jpg

clean:
	rm -rf $(BUILD) $(TARGET).elf $(TARGET).nro
