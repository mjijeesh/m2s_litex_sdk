# ==============================================================================
# firmware/blinky_uart_demo/Makefile — Build for eSRAM (default) or standalone eNVM
#
# Examples:
#   make                                   # Build blinky_uart_demo.bin for eSRAM (0x20000000)
#   make serialboot UART_PORT=/dev/ttyUSB0 # Upload to eSRAM via LiteX BIOS + litex_term
#   make run-esram                         # Upload to eSRAM directly via OpenOCD JTAG
#   make LINK_TARGET=envm flash-envm       # Build & flash standalone image to eNVM
# ==============================================================================
CROSS_COMPILE   ?= arm-none-eabi-
CC              := $(CROSS_COMPILE)gcc
OBJCOPY         := $(CROSS_COMPILE)objcopy
SIZE            := $(CROSS_COMPILE)size

LITEX_BUILD_DIR ?= ../../build/creative_litex
LITEX_INC       := $(LITEX_BUILD_DIR)/software/include
CPU_DIR         := ../../litex_sf2/cpu/smartfusion2_m3
UART_PORT       ?= /dev/ttyUSB0
UART_BAUD       ?= 115200
LINK_TARGET     ?= esram

# Auto-locate upstream LiteX software/include directory from active Python environment
LITEX_SOC_INC   ?= $(shell python3 -c "import litex, pathlib; print(pathlib.Path(litex.__file__).resolve().parent / 'soc/software/include')")

ifeq ($(LINK_TARGET),envm)
    LD_SCRIPT := linker_envm.ld
    TARGET    := blinky_uart_demo_envm
else
    LD_SCRIPT := linker_esram.ld
    TARGET    := blinky_uart_demo
endif

CFLAGS  := -mcpu=cortex-m3 -mthumb -mno-unaligned-access -Os -g3 \
           -ffunction-sections -fdata-sections -Wall \
           -I$(CPU_DIR) -I$(LITEX_INC) -I$(LITEX_INC)/generated -I$(LITEX_SOC_INC)
LDFLAGS := -T $(LD_SCRIPT) -nostartfiles --specs=nano.specs --specs=nosys.specs -Wl,--gc-sections

all: $(TARGET).bin
	$(SIZE) $(TARGET).elf

$(TARGET).elf: $(CPU_DIR)/crt0.S main.c $(LD_SCRIPT)
	$(CC) $(CFLAGS) $(CPU_DIR)/crt0.S main.c $(LDFLAGS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

serialboot:
	$(MAKE) LINK_TARGET=esram blinky_uart_demo.bin
	litex_term $(UART_PORT) --speed $(UART_BAUD) --kernel blinky_uart_demo.bin --kernel-adr 0x20000000

run-esram:
	$(MAKE) LINK_TARGET=esram blinky_uart_demo.bin
	bash ../../scripts/sf2_openocd.sh run-esram blinky_uart_demo.bin M2S025

flash-envm:
	$(MAKE) LINK_TARGET=envm blinky_uart_demo_envm.bin
	bash ../../scripts/sf2_openocd.sh flash-envm blinky_uart_demo_envm.bin M2S025

clean:
	rm -f blinky_uart_demo.elf blinky_uart_demo.bin blinky_uart_demo_envm.elf blinky_uart_demo_envm.bin

.PHONY: all clean serialboot run-esram flash-envm
