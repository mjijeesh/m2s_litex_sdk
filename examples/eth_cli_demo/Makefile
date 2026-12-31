# Reuse compiler flags, CPU architecture flags, and generated headers from the SoC build
BUILD_DIR?=../../build/creative_litex

include $(BUILD_DIR)/software/include/generated/variables.mak
include $(SOC_DIRECTORY)/software/common.mak

OBJECTS = crt0.o main.o

# -Os + section garbage collection keeps the full TCP/HTTP/DHCP/ICMP suite under 32 KiB
CFLAGS += -Os -ffunction-sections -fdata-sections -Wall -Wextra -I.

# -DNO_MDDR_INIT skips re-running MDDR calibration in crt0.S since the eNVM BIOS
# already initialized the 64 MiB DDR2 controller before serialboot handoff
ASFLAGS = $(CPUFLAGS) -DNO_MDDR_INIT -I$(BUILD_DIR)/software/include

all: eth_cli_demo.bin

%.bin: %.elf
	$(OBJCOPY) -O binary $< $@
	@chmod -x $@
	@echo "Built $@"
	@$(CROSS_COMPILE)size $<

# Link against libliteeth (for mdio_read/mdio_write), libbase, and picolibc
eth_cli_demo.elf: $(OBJECTS) linker.ld
	$(CC) $(LDFLAGS) -L$(BUILD_DIR)/software/include \
		-L$(BUILD_DIR)/software/libliteeth \
		-L$(BUILD_DIR)/software/libbase \
		-L$(BUILD_DIR)/software/libc \
		-Wl,--gc-sections -T linker.ld -N -o $@ $(OBJECTS) \
		-Wl,--start-group -lliteeth -lbase -lc -lgcc -Wl,--end-group

crt0.o: $(CPU_DIRECTORY)/crt0.S
	$(CC) $(ASFLAGS) -c $< -o $@

main.o: main.c
	$(compile)

clean:
	$(RM) $(OBJECTS) eth_cli_demo.elf eth_cli_demo.bin .*~ *~

.PHONY: all clean