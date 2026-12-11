# StratosNX-CFW Bootloader Makefile (BPMP ARM7TDMI bare-metal payload.bin)

PREFIX := arm-none-eabi-
CC      := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy
SIZE    := $(PREFIX)size

IPL_LOAD_ADDR := 0x40008000
TARGET        := payload
BUILDDIR      := build
OUTPUTDIR     := output
SOURCEDIR     := src
BDKDIR        := bdk

VPATH := $(SOURCEDIR) $(BDKDIR) $(dir $(wildcard $(BDKDIR)/*/)) $(dir $(wildcard $(BDKDIR)/*/*/)) $(BDKDIR)/libs/fatfs

# Startup & StratosNX bootloader sources
OBJS := start exception_handlers reloc_stub main ui emummc_cfg emummc_create emummc_wizard boot_actions gfx dock_log dock_pd dp_dock

# Hekate v6.5.5 BDK hardware drivers (Erista + Mariko V2 + OLED)
OBJS += heap bpmp ccplex clock di vic i2c irq timer \
        mc sdram minerva smmu \
        gpio pinmux pmc se tsec fuse kfuse \
        sdmmc sdmmc_driver sd emmc nx_emmc_bis \
        bq24193 max17050 max7762x max77620-rtc regulator_5v \
        hw_init touch btn util sprintf \
        diskio ff ffunicode ffsystem

OBJS := $(addprefix $(BUILDDIR)/, $(addsuffix .o, $(OBJS)))

GFX_INC   := '"../$(SOURCEDIR)/gfx.h"'
FFCFG_INC := '"../$(SOURCEDIR)/ffconf.h"'

CUSTOMDEFINES := -DIPL_LOAD_ADDR=$(IPL_LOAD_ADDR) \
                 -DBDK_MALLOC_NO_DEFRAG \
                 -DBDK_WATCHDOG_FIQ_ENABLE \
                 -DGFX_INC=$(GFX_INC) \
                 -DFFCFG_INC=$(FFCFG_INC)

WARNINGS := -Wall -Wsign-compare -Wno-array-bounds -Wno-stringop-overread -Wno-stringop-overflow
ARCH     := -march=armv4t -mtune=arm7tdmi -mthumb -mthumb-interwork $(WARNINGS)
CFLAGS   := $(ARCH) -Os -nostdlib -ffunction-sections -fdata-sections -fomit-frame-pointer -fno-inline -std=gnu11 -I./$(BDKDIR) -I./$(SOURCEDIR) $(CUSTOMDEFINES)
ASFLAGS  := -march=armv4t -mtune=arm7tdmi -mthumb-interwork -I./$(BDKDIR) -I./$(SOURCEDIR) $(CUSTOMDEFINES)
LDFLAGS  := $(ARCH) -nostartfiles -Wl,--nmagic,--gc-sections,--no-warn-rwx-segments -Xlinker --defsym=IPL_LOAD_ADDR=$(IPL_LOAD_ADDR)

.PHONY: all clean

all: $(OUTPUTDIR)/$(TARGET).bin
	@$(SIZE) $(BUILDDIR)/$(TARGET).elf

$(OUTPUTDIR)/$(TARGET).bin: $(BUILDDIR)/$(TARGET).elf
	@mkdir -p $(OUTPUTDIR)
	$(OBJCOPY) -S -O binary $< $@

$(BUILDDIR)/$(TARGET).elf: $(OBJS)
	$(CC) $(LDFLAGS) -T $(SOURCEDIR)/link.ld $^ -lgcc -o $@

$(BUILDDIR)/%.o: %.c
	@mkdir -p $(BUILDDIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILDDIR)/%.o: %.S
	@mkdir -p $(BUILDDIR)
	$(CC) $(ASFLAGS) -c $< -o $@

clean:
	rm -rf $(BUILDDIR) $(OUTPUTDIR)
