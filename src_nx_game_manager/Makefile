#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment. export DEVKITPRO=<path to>/devkitPro")
endif

TOPDIR ?= $(CURDIR)
PORTLIBS_PATH ?= $(DEVKITPRO)/portlibs
include $(DEVKITPRO)/libnx/switch_rules
PORTLIBS := $(DEVKITPRO)/portlibs/switch

#---------------------------------------------------------------------------------
# TARGET is the name of the output (.nro)
#---------------------------------------------------------------------------------
TARGET		:=	NXXCIConverter
BUILD		:=	build
SOURCES		:=	source source/core source/ui
DATA		:=	data
INCLUDES	:=	source

APP_TITLE	:=	NX XCI Converter
APP_AUTHOR	:=	StratosNX CFW Team
APP_VERSION	:=	1.0.0
APP_ICON	:=	$(TOPDIR)/icon.jpg

#---------------------------------------------------------------------------------
# Compiler & Linker options
#---------------------------------------------------------------------------------
ARCH		:=	-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE

CFLAGS		:=	-g -Wall -Wextra -O2 -ffunction-sections \
				$(ARCH) $(DEFINES) \
				-I$(PORTLIBS)/include/SDL2 \
				-I$(PORTLIBS)/include/freetype2 \
				-I$(TOPDIR)/../repoatmosphere/libraries/libstratosphere/source/util

CFLAGS		+=	$(INCLUDE) -D__SWITCH__

CXXFLAGS	:=	$(CFLAGS) -fno-rtti -fno-exceptions
ASFLAGS		:=	-g $(ARCH)
LDFLAGS		:=	-specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

# Optional GPL libusbhsfs extras (set USBHSFS_GPL=1 if libusbhsfs was built with BUILD_TYPE=GPL)
USBHSFS_EXTRA_LIBS :=
ifeq ($(USBHSFS_GPL),1)
USBHSFS_EXTRA_LIBS := -lntfs-3g -llwext4
endif

LIBS		:=	-lusbhsfs $(USBHSFS_EXTRA_LIBS) \
				-lSDL2_ttf -lfreetype -lharfbuzz -lpng16 -lbz2 -lz \
				-lSDL2 -lEGL -lglapi -ldrm_nouveau \
				-ljpeg -lnx -lm -lstdc++

#---------------------------------------------------------------------------------
# Library search directories (supports both portlibs and $(DEVKITPRO)/libusbhsfs)
#---------------------------------------------------------------------------------
LIBDIRS		:=	$(PORTLIBS) $(LIBNX) $(DEVKITPRO)/libusbhsfs

#---------------------------------------------------------------------------------
# No real need to edit anything past this point
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
					$(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
BINFILES	:=	$(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
	export LD	:=	$(CC)
else
	export LD	:=	$(CXX)
endif

export OFILES_BIN	:=	$(addsuffix .o,$(BINFILES))
export OFILES_SRC	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES		:=	$(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN	:=	$(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
					$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
					-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export NROFLAGS	:=	--icon=$(APP_ICON) --nacp=$(OUTPUT).nacp

.PHONY: $(BUILD) clean all

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nacp $(TARGET).elf

else

.PHONY: all

DEPENDS	:=	$(OFILES:.o=.d)

all: $(OUTPUT).nro

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp
$(OUTPUT).elf: $(OFILES)

$(OFILES_SRC): $(HFILES_BIN)

-include $(DEPENDS)

endif
