# StratosNX-CFW Bootloader Makefile
# Builds:
#   1) Stage 1 IRAM loader + built-in fallback menu: output/payload.bin  (0x40008000, <= 128 KiB)
#   2) Stage 2 DRAM interactive menu + Bluetooth Classic: output/bootmenu.bin (0x81000000, SNX2 + CRC32)

PREFIX := arm-none-eabi-
CC      := $(PREFIX)gcc
OBJCOPY := $(PREFIX)objcopy
SIZE    := $(PREFIX)size
PYTHON  := python

IPL_LOAD_ADDR := 0x40008000
TARGET        := payload
S2_TARGET     := bootmenu
BUILDDIR      := build
S2_BUILDDIR   := build_s2
OUTPUTDIR     := output
SOURCEDIR     := src
STAGE2DIR     := stage2
BDKDIR        := bdk

VPATH := $(SOURCEDIR) $(STAGE2DIR) $(STAGE2DIR)/bt $(BDKDIR) $(dir $(wildcard $(BDKDIR)/*/)) $(dir $(wildcard $(BDKDIR)/*/*/)) $(BDKDIR)/libs/fatfs

# Hekate v6.5.5 BDK hardware drivers (Erista + Mariko V2 + OLED)
BDK_OBJS := heap bpmp ccplex clock di vic i2c irq timer \
            mc sdram minerva smmu \
            gpio pinmux pmc se tsec fuse kfuse \
            sdmmc sdmmc_driver sd emmc nx_emmc_bis \
            bq24193 max17050 max7762x max77620-rtc regulator_5v \
            hw_init touch btn util sprintf \
            diskio ff ffunicode ffsystem

# Stage 1 (IRAM 0x40008000): minimal loader + intact fallback boot menu
OBJS := start exception_handlers reloc_stub main stage2_loader \
        ui emummc_cfg emummc_create emummc_wizard boot_actions gfx dock_log dock_pd dp_dock \
        $(BDK_OBJS)
OBJS := $(addprefix $(BUILDDIR)/, $(addsuffix .o, $(OBJS)))

# Stage 2 (DRAM 0x81000000): full UI + Bluetooth Classic BR/EDR stack + Nintendo Switch HID
S2_OBJS := stage2_start exception_handlers reloc_stub stage2_main boot_input \
           bt_uart_d bt_db bt_bcm4356 bt_hci bt_l2cap bt_nx_hid bt_manager \
           ui emummc_cfg emummc_create emummc_wizard boot_actions gfx dock_log dock_pd dp_dock \
           $(BDK_OBJS)
S2_OBJS := $(addprefix $(S2_BUILDDIR)/, $(addsuffix .o, $(S2_OBJS)))

GFX_INC   := '"../$(SOURCEDIR)/gfx.h"'
FFCFG_INC := '"../$(SOURCEDIR)/ffconf.h"'

COMMON_DEFINES := -DIPL_LOAD_ADDR=$(IPL_LOAD_ADDR) \
                  -DBDK_MALLOC_NO_DEFRAG \
                  -DBDK_WATCHDOG_FIQ_ENABLE \
                  -DGFX_INC=$(GFX_INC) \
                  -DFFCFG_INC=$(FFCFG_INC)

WARNINGS := -Wall -Wsign-compare -Wno-array-bounds -Wno-stringop-overread -Wno-stringop-overflow
ARCH     := -march=armv4t -mtune=arm7tdmi -mthumb -mthumb-interwork $(WARNINGS)
CFLAGS   := $(ARCH) -Os -nostdlib -ffunction-sections -fdata-sections -fomit-frame-pointer -fno-inline -std=gnu11 -I./$(BDKDIR) -I./$(SOURCEDIR) $(COMMON_DEFINES)
S2_CFLAGS := $(CFLAGS) -I./$(STAGE2DIR) -I./$(STAGE2DIR)/bt -DSTRATOS_STAGE2
ASFLAGS  := -march=armv4t -mtune=arm7tdmi -mthumb-interwork -I./$(BDKDIR) -I./$(SOURCEDIR) $(COMMON_DEFINES)
LDFLAGS  := $(ARCH) -nostartfiles -Wl,--nmagic,--gc-sections,--no-warn-rwx-segments -Xlinker --defsym=IPL_LOAD_ADDR=$(IPL_LOAD_ADDR)
S2_LDFLAGS := $(ARCH) -nostartfiles -Wl,--nmagic,--gc-sections,--no-warn-rwx-segments

.PHONY: all stage1 stage2 clean

all: stage1 stage2

stage1: $(OUTPUTDIR)/$(TARGET).bin
	@$(SIZE) $(BUILDDIR)/$(TARGET).elf

stage2: $(OUTPUTDIR)/$(S2_TARGET).bin
	@$(SIZE) $(S2_BUILDDIR)/$(S2_TARGET).elf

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

$(OUTPUTDIR)/$(S2_TARGET).bin: $(S2_BUILDDIR)/$(S2_TARGET).elf
	@mkdir -p $(OUTPUTDIR)
	$(OBJCOPY) -S -O binary $< $@
	$(PYTHON) tools/pack_stage2.py $@

$(S2_BUILDDIR)/$(S2_TARGET).elf: $(S2_OBJS)
	$(CC) $(S2_LDFLAGS) -T $(STAGE2DIR)/link_stage2.ld $^ -lgcc -o $@

$(S2_BUILDDIR)/%.o: %.c
	@mkdir -p $(S2_BUILDDIR)
	$(CC) $(S2_CFLAGS) -c $< -o $@

$(S2_BUILDDIR)/%.o: %.S
	@mkdir -p $(S2_BUILDDIR)
	$(CC) $(ASFLAGS) -DSTRATOS_STAGE2 -c $< -o $@

clean:
	rm -rf $(BUILDDIR) $(S2_BUILDDIR) $(OUTPUTDIR)
