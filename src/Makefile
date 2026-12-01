# Build the PS5 payload (ps5-payload-sdk)
#   export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
#   make                             -> "GTAVI UnlockFPS_v<version>.elf"
#   make send PS5_HOST=192.168.x.x   -> push to elfldr (port 9021)
PS5_HOST ?= ps5
PS5_PORT ?= 9021

ifeq ($(PS5_PAYLOAD_SDK),)
    ifneq ($(MAKECMDGOALS),clean)
        $(error PS5_PAYLOAD_SDK is undefined)
    endif
else
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
endif

TOOL_VERSION := $(shell sed -n 's/^\#define TOOL_VERSION "\(.*\)"/\1/p' gtavi-unlockfps.c)
ELF := GTAVI UnlockFPS_v$(TOOL_VERSION).elf

CFLAGS := -Wall -Wextra -Werror -Os
FG_CFLAGS := -Os -fPIE -ffreestanding -fno-stack-protector \
             -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-plt -fno-jump-tables \
             -Wall -Wextra -Werror
GPU_AS := $(shell command -v clang-18 || command -v clang)
GPU_OBJCOPY := $(shell command -v llvm-objcopy-18 || command -v llvm-objcopy || echo $(OBJCOPY))

all: gtavi

fg_runtime_blob.h: fg_runtime.c fg_runtime.h fg_runtime.ld
	$(CC) $(FG_CFLAGS) -c fg_runtime.c -o fg_runtime.o
	$(LD) -T fg_runtime.ld --build-id=none -o fg_runtime.elf fg_runtime.o
	$(OBJCOPY) -O binary -j .text fg_runtime.elf fg_runtime.bin
	{ echo '/* Auto-generated from fg_runtime.c */'; \
	  echo 'static const uint8_t FG_RUNTIME_BLOB[] = {'; \
	  od -An -tx1 -v fg_runtime.bin | awk '{ for (i=1; i<=NF; i++) printf "0x%s,", $$i; printf "\n"; }'; \
	  echo '};'; } > $@
	rm -f fg_runtime.o fg_runtime.elf fg_runtime.bin

fg_shader_blob.h: fg_blend.s
	$(GPU_AS) -x assembler --target=amdgcn-amd-amdhsa -mcpu=gfx1013 -mwavefrontsize64 -c fg_blend.s -o fg_blend.o
	$(GPU_OBJCOPY) -O binary -j .text fg_blend.o fg_blend.bin
	{ echo '/* Auto-generated from fg_blend.s (PS5 Oberon gfx1013) */'; \
	  echo 'static const uint8_t FG_SHADER_BLOB[] = {'; \
	  od -An -tx1 -v fg_blend.bin | awk '{ for (i=1; i<=NF; i++) printf "0x%s,", $$i; printf "\n"; }'; \
	  echo '};'; } > $@
	rm -f fg_blend.o fg_blend.bin

gtavi: fg_runtime_blob.h fg_shader_blob.h fg_integration.inc fg_runtime.h
	$(CC) $(CFLAGS) -o "$(ELF)" gtavi-unlockfps.c ptwalk.c

send: gtavi
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) "$(ELF)"

clean:
	rm -f "$(ELF)" gtavi-unlockfps.elf fg_runtime.o fg_runtime.elf fg_runtime.bin fg_runtime_blob.h fg_blend.o fg_blend.bin fg_shader_blob.h

.PHONY: all gtavi send clean
