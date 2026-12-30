BUILD_DIR    ?= ../../build/creative_litex
INC_DIR       = $(BUILD_DIR)/software/include
LIBBASE_DIR   = $(BUILD_DIR)/software/libbase
LIBC_DIR      = $(BUILD_DIR)/software/libc
LIBCRT_DIR    = $(BUILD_DIR)/software/libcompiler_rt
CPU_DIR       = ../../litex_sf2/cpu/smartfusion2_m3

CROSS_COMPILE ?= arm-none-eabi-
CC      = $(CROSS_COMPILE)gcc
OBJCOPY = $(CROSS_COMPILE)objcopy
SIZE    = $(CROSS_COMPILE)size

OUT_DIR = build
TARGET  = xip_demo

CFLAGS  = -mcpu=cortex-m3 -mthumb -O2 -ffunction-sections -fdata-sections -Wall -Wextra
CFLAGS += -I$(INC_DIR) -I$(INC_DIR)/generated -I$(CPU_DIR)

LDFLAGS = -mcpu=cortex-m3 -mthumb -nostartfiles -Wl,--gc-sections
LDFLAGS += -L$(INC_DIR) -Tlinker_xip.ld
LDFLAGS += -L$(LIBCRT_DIR) -L$(LIBBASE_DIR) -L$(LIBC_DIR)

LIBS = -Wl,--start-group -lcompiler_rt -lbase -lc -lgcc -Wl,--end-group

SRCS = main.c
OBJS = $(patsubst %.c,$(OUT_DIR)/%.o,$(SRCS)) $(OUT_DIR)/crt0.o

.PHONY: all clean

all: $(OUT_DIR)/$(TARGET).bin

$(OUT_DIR):
	mkdir -p $(OUT_DIR)

$(OUT_DIR)/crt0.o: $(CPU_DIR)/crt0.S | $(OUT_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT_DIR)/%.o: %.c | $(OUT_DIR)
	$(CC) $(CFLAGS) -c $< -o $@

$(OUT_DIR)/$(TARGET).elf: $(OBJS) linker_xip.ld
	$(CC) $(LDFLAGS) $(OBJS) $(LIBS) -o $@
	$(SIZE) $@

$(OUT_DIR)/$(TARGET).bin: $(OUT_DIR)/$(TARGET).elf
	$(OBJCOPY) -O binary $< $@

clean:
	rm -rf $(OUT_DIR)