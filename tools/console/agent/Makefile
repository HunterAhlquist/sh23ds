# The boot agent (source/main.c), built by tools/console/build.sh in the devkitARM image. It shares the
# console test link with the game: port/source/devlink.c.
ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

TARGET		:=	devagent
BUILD		:=	build
PORT		:=	../../../port
APP_TITLE	:=	sh23ds boot agent
APP_DESCRIPTION	:=	Takes builds and tests over Wi-Fi
APP_AUTHOR	:=	sh23ds
CFILES		:=	source/main.c $(PORT)/source/devlink.c
OFILES		:=	$(BUILD)/main.o $(BUILD)/devlink.o

ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS	:=	-g -Wall -O2 -mword-relocations -ffunction-sections $(ARCH) -I$(PORT)/source -I$(CTRULIB)/include \
			-D__3DS__ -DSH23DS_DEVLINK
LDFLAGS	:=	-specs=3dsx.specs -g $(ARCH) -Wl,--wrap=aptMainLoop,--wrap=svcBreak -L$(CTRULIB)/lib
LIBS	:=	-lctru -lm
_3DSXFLAGS	+=	--smdh=$(TARGET).smdh

.PHONY: all clean
all: $(TARGET).3dsx

$(TARGET).3dsx: $(TARGET).elf $(TARGET).smdh

$(TARGET).elf: $(OFILES)
	$(CC) $(LDFLAGS) $(OFILES) $(LIBS) -o $@

$(TARGET).smdh: Makefile
	@smdhtool --create "$(APP_TITLE)" "$(APP_DESCRIPTION)" "$(APP_AUTHOR)" $(CTRULIB)/default_icon.png $@

$(BUILD)/main.o: source/main.c $(PORT)/source/devlink.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/devlink.o: $(PORT)/source/devlink.c $(PORT)/source/devlink.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	@rm -fr $(BUILD) $(TARGET).3dsx $(TARGET).elf $(TARGET).smdh
