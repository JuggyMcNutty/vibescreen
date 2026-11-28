#
# Makefile
#
ifdef CROSS_COMPILE
CC 	= $(CROSS_COMPILE)gcc
CXX = $(CROSS_COMPILE)g++
CPP = $(CC) -E
AS 	= $(CROSS_COMPILE)as
LD	= $(CROSS_COMPILE)ld
AR	= $(CROSS_COMPILE)ar
NM	= $(CROSS_COMPILE)nm
STRIP 	= $(CROSS_COMPILE)strip
endif

LVGL_DIR_NAME 	?= lvgl
LVGL_DIR 		?= .

WARNINGS		:= -Wall -Wextra -Wno-unused-function -Wno-error=strict-prototypes -Wpointer-arith \
					-fno-strict-aliasing -Wno-error=cpp -Wuninitialized -Wmaybe-uninitialized -Wno-unused-parameter -Wno-missing-field-initializers -Wtype-limits -Wsizeof-pointer-memaccess \
					-Wno-format-nonliteral -Wno-cast-qual -Wunreachable-code -Wno-switch-default -Wreturn-type -Wmultichar -Wformat-security -Wno-error=pedantic \
					-Wno-sign-compare -Wdouble-promotion -Wclobbered -Wempty-body -Wtype-limits -Wshift-negative-value \
					-Wno-unused-value -Wno-unused-parameter -Wno-missing-field-initializers -Wuninitialized -Wmaybe-uninitialized -Wall -Wextra -Wno-unused-parameter \
					-Wno-missing-field-initializers -Wtype-limits -Wsizeof-pointer-memaccess -Wno-format-nonliteral -Wpointer-arith -Wno-cast-qual \
					-Wunreachable-code -Wno-switch-default -Wreturn-type -Wmultichar -Wformat-security -Wno-sign-compare
# -funwind-tables is needed on the C sources, not just the C++ ones. Panel
# callbacks are invoked by LVGL, so an exception thrown in one has to unwind
# back through LVGL's C frames to reach any catch of ours. Without unwind tables
# in those objects the unwinder gives up and calls std::terminate instead.
#
# x86-64 emits them for C by default and mips does not, so leaving this out
# makes exception handling appear to work in the simulator while doing nothing
# on the printer.
CFLAGS 			?= -O3 -g0 -MD -MP -funwind-tables -I$(LVGL_DIR)/ $(WARNINGS)
LDFLAGS 		?= $(LINK_MODE) -lm -Llibhv/lib -Lspdlog/build -l:libhv.a -Lmbedtls/library -l:libmbedtls.a -l:libmbedx509.a -l:libmbedcrypto.a -latomic -lpthread -Lwpa_supplicant/wpa_supplicant/ -l:libwpa_client.a -lstdc++fs -l:libspdlog.a
BIN 			= guppyscreen
BUILD_DIR 		= ./build
BUILD_OBJ_DIR 	= $(BUILD_DIR)/obj
BUILD_BIN_DIR 	= $(BUILD_DIR)/bin
SPDLOG_DIR		= spdlog

prefix 			?= /usr
bindir 			?= $(prefix)/bin

#Collect the files to compile
MAINSRC = 		$(filter-out $(LVGL_DIR)/src/kd_graphic_mode.cpp, $(wildcard $(LVGL_DIR)/src/*.cpp))

include $(LVGL_DIR)/lvgl/lvgl.mk
include $(LVGL_DIR)/lv_drivers/lv_drivers.mk

CSRCS 			+= $(wildcard $(LVGL_DIR)/assets/*.c)
CSRCS 			+= $(wildcard $(LVGL_DIR)/assets/fonts/*.c)
CSRCS			+= $(wildcard $(LVGL_DIR)/lv_touch_calibration/*.c)

ASSET_DIR		= material
ifdef GUPPY_SMALL_SCREEN
ASSET_DIR		= material_46
DEFINES			+= -D GUPPY_SMALL_SCREEN
endif


ifdef GUPPY_ROTATE
DEFINES			+= -D GUPPY_ROTATE
endif


ifeq ($(GUPPY_THEME),zbolt)
CSRCS 			+= $(wildcard $(LVGL_DIR)/assets/zbolt/*.c)
DEFINES			+= -D ZBOLT
else
CSRCS 			+= $(wildcard $(LVGL_DIR)/assets/$(ASSET_DIR)/*.c)
endif

ifdef GUPPYSCREEN_VERSION
DEFINES			+= -D GUPPYSCREEN_VERSION="\"${GUPPYSCREEN_VERSION}\""
endif

OBJEXT 			?= .o

AOBJS 			= $(ASRCS:.S=$(OBJEXT))
COBJS 			= $(CSRCS:.c=$(OBJEXT))

MAINOBJ 		= $(MAINSRC:.cpp=$(OBJEXT))
DEPS                    = $(addprefix $(BUILD_OBJ_DIR)/, $(patsubst %.o, %.d, $(MAINOBJ)))

OBJS 			= $(AOBJS) $(COBJS) $(MAINOBJ)
TARGET 			= $(addprefix $(BUILD_OBJ_DIR)/, $(patsubst ./%, %, $(OBJS)))

INC 				:= -I./ -I./lvgl/ -I./lv_touch_calibration -I./spdlog/include -Ilibhv/include -Iwpa_supplicant/src/common
LDLIBS	 			:= -lm

# Our translation units pull in hv/hssl.h transitively, and it decides whether
# to declare HV_WITHOUT_SSL from this. It has to match what libhv itself was
# compiled with, which the libhv.a rule below sets.
DEFINES				+= -D _GNU_SOURCE -DSPDLOG_COMPILED_LIB -D WITH_MBEDTLS

ifdef EVDEV_CALIBRATE
DEFINES +=  -D EVDEV_CALIBRATE
endif

# SIMULATION is enabled by default, need CROSS_COMPILE variable to do MIPS build
ifndef CROSS_COMPILE
DEFINES +=  -D LV_BUILD_TEST=0 -D SIMULATOR
LDLIBS += -lSDL2
else
# Link the printer binary statically. The K1 firmware's glibc version moves
# between releases, and a static binary is immune to that. The simulator cannot
# do the same, because distributions ship SDL2 as a shared library only.
LINK_MODE := -static
endif

COMPILE_CC				= $(CC) $(CFLAGS) $(INC) $(DEFINES)
# Use the C++ driver for C++ sources. This used to be $(CC), which only worked
# because gcc dispatches on the file extension, and would break with any CC
# that is a C-only compiler.
COMPILE_CXX				= $(CXX) $(CFLAGS) $(INC) $(DEFINES)

# Job count for the sub-makes below. This has to be a real shell call
# rather than -j$(nproc): make expands $(nproc) itself, finds no variable
# by that name, substitutes nothing, and leaves a bare -j that forks one
# job per source file. Override with NPROC=<n> to cap it.
NPROC ?= $(shell nproc)

## MAINOBJ -> OBJFILES

all: default

# WITH_MBEDTLS on the command line beats the WITH_MBEDTLS=no in libhv's own
# config.mk, because make gives command-line variables precedence over anything
# an included makefile sets. That saves patching a file inside the submodule.
#
# INCDIRS and LIBDIRS are both "override ... +=" in libhv/Makefile.in, so values
# passed here are kept and appended to rather than discarded. LIBDIRS is needed
# even though we only ever link the static archive: libhv's own target builds
# TARGET_TYPE="SHARED|STATIC", and the shared half links -lmbedtls.
libhv.a: libmbedtls.a
	$(MAKE) -C libhv -j$(NPROC) libhv WITH_MBEDTLS=yes \
		INCDIRS=$(CURDIR)/mbedtls/include LIBDIRS=$(CURDIR)/mbedtls/library

# Built with mbedtls's own makefile rather than its CMake, to stay with the
# in-tree, in-place pattern libhv and libwpa_client already use.
#
# CFLAGS has to be given in full because library/Makefile only defaults it with
# ?=, so naming it here replaces the -O2 that default carried. -fPIC is for
# libhv's shared library, which would otherwise fail to link against these
# archives; libhv compiles itself -fPIC for the same reason, and the binary we
# ship is static either way.
#
# mbedtls only calls getrandom() under glibc, so on the musl mips build every
# entropy read goes to MBEDTLS_PLATFORM_DEV_RANDOM, which 3.6.6 changed from
# /dev/urandom to /dev/random. On the printers' 4.4 kernel /dev/random blocks
# until the kernel has credited entropy for the whole read, and seeding a DRBG
# reads 2048 bits from a pool that idles under 900. That held startup for 8
# seconds on a K1 Max and kept a Nebula Pad on its boot logo, issue #6.
# KTls::init waits for the kernel's CRNG to be seeded before this is read,
# which is the one case /dev/random was guarding against.
libmbedtls.a:
	$(MAKE) -C mbedtls -j$(NPROC) lib CC=$(CC) AR=$(AR) \
		CFLAGS="-O2 -fPIC -DMBEDTLS_PLATFORM_DEV_RANDOM='\"/dev/urandom\"'"

libspdlog.a:
	@mkdir -p $(SPDLOG_DIR)/build
	@cmake -B $(SPDLOG_DIR)/build -S $(SPDLOG_DIR)/ -DCMAKE_CXX_COMPILER=$(CXX)
	$(MAKE) -C $(SPDLOG_DIR)/build -j$(NPROC)

# hostap 2.12 dropped CROSS_COMPILE from its build system: its Makefile no
# longer derives CC from it, so a cross build now needs CC and AR passed in.
# $(CC)/$(AR) are the cross tools under CROSS_COMPILE and plain cc/ar otherwise,
# which is what the simulator wants.
wpaclient:
	$(MAKE) -C wpa_supplicant/wpa_supplicant -j$(NPROC) CC='$(CC)' AR='$(AR)' libwpa_client.a

$(BUILD_OBJ_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	@$(COMPILE_CXX) -std=c++17 $(CFLAGS) -c $< -o $@
	@echo "CXX $<"

$(BUILD_OBJ_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	@$(COMPILE_CC)  $(CFLAGS) -c $< -o $@
	@echo "CC $<"

$(BUILD_OBJ_DIR)/kd_graphic_mode.o: src/kd_graphic_mode.cpp
	@mkdir -p $(dir $@)
	@$(COMPILE_CC)  $(CFLAGS) -c $< -o $@
	@echo "CC $<"

# $(LINK_MODE), so this is static like the main binary. It was linked with no
# flags at all, and built against Arm's toolchain that produced a binary
# demanding GLIBC_2.34, which will not start on a Debian 11 arm64 image. Only
# $(LINK_MODE) and not $(LDFLAGS): this program needs libhv and spdlog about as
# much as it needs a websocket.
kd_graphic_mode: $(BUILD_OBJ_DIR)/kd_graphic_mode.o
	$(CC) $(LINK_MODE) -o $(BUILD_BIN_DIR)/kd_graphic_mode $(BUILD_OBJ_DIR)/kd_graphic_mode.o

default: $(TARGET)
	@mkdir -p $(dir $(BUILD_BIN_DIR)/)
	$(CXX) -o $(BUILD_BIN_DIR)/$(BIN) $(TARGET) $(LDFLAGS) $(LDLIBS)
	@echo "CXX $<"

spdlogclean:
	rm -rf $(SPDLOG_DIR)/build

libhvclean:
	$(MAKE) -C libhv clean

mbedtlsclean:
	$(MAKE) -C mbedtls clean

wpaclean:
	$(MAKE) -C wpa_supplicant/wpa_supplicant clean

clean:
	rm -rf $(BUILD_DIR)

install:
	install -d $(DESTDIR)$(bindir)
	install $(BUILD_BIN_DIR)/$(BIN) $(DESTDIR)$(bindir)

uninstall:
	$(RM) -r $(addprefix $(DESTDIR)$(bindir)/,$(BIN))

build:
	$(MAKE) wpaclean
	$(MAKE) wpaclient
	$(MAKE) mbedtlsclean
	$(MAKE) libmbedtls.a
	$(MAKE) libhvclean
	$(MAKE) libhv.a
	$(MAKE) spdlogclean
	$(MAKE) libspdlog.a
	$(MAKE) clean
	$(MAKE) -j$(NPROC)

-include			$(DEPS)
