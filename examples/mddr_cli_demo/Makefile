BUILD_DIR?=../../build/creative_litex

include $(BUILD_DIR)/software/include/generated/variables.mak
include $(SOC_DIRECTORY)/software/common.mak

OBJECTS = crt0.o safe_access.o main.o

# Keep startup safe even if crt0.S still contains the NO_MDDR_INIT guard
CFLAGS += -Os -ffreestanding -fno-builtin -Wall -Wextra -I.
ASFLAGS = $(CPUFLAGS) -DNO_MDDR_INIT -I$(BUILD_DIR)/software/include

all: mddr_cli_demo.bin

%.bin: %.elf
	$(OBJCOPY) -O binary $< $@
	@chmod -x $@
	@echo "Built $@"
	@$(CROSS_COMPILE)size $<

mddr_cli_demo.elf: $(OBJECTS) linker.ld
	$(CC) $(LDFLAGS) -L$(BUILD_DIR)/software/include -nostdlib -Wl,--gc-sections -T linker.ld -o $@ $(OBJECTS) -lgcc

crt0.o: $(CPU_DIRECTORY)/crt0.S
	$(CC) $(ASFLAGS) -c $< -o $@

safe_access.o: safe_access.S
	$(CC) $(ASFLAGS) -c $< -o $@

main.o: main.c sys_config_mddr_define.h
	$(compile)

clean:
	$(RM) $(OBJECTS) mddr_cli_demo.elf mddr_cli_demo.bin .*~ *~

.PHONY: all clean
