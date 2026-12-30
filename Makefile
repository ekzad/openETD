VERSION := 0.5 # will be updated to v1 when the doctor command is complete
PROJECT := openETD
kernelname := fatbird # my key fob is a fat bird

ifeq ($(OS),Windows_NT)
  SHELL     := C:/msys64/usr/bin/sh.exe
  MSYS_USR  := /c/msys64/usr/bin
  MSYS_UCRT := /c/msys64/ucrt64/bin
  LLVM_DIR  := /c/Program\ Files/LLVM/bin
  NASM_DIR  := /c/Program\ Files/NASM
  export PATH := $(MSYS_USR):$(MSYS_UCRT):$(LLVM_DIR):$(NASM_DIR):$(PATH)
  ifeq ($(origin CC),default)
    CC := clang.exe
  endif
  ifeq ($(origin LD),default)
    LD := ld.lld.exe
  endif
  NASM ?= nasm.exe
else
  ifeq ($(origin CC),default)
    CC := clang
  endif
  ifeq ($(origin LD),default)
    LD := ld.lld
  endif
  NASM ?= nasm
endif

XORRISO ?= xorriso
QEMU    ?= qemu-system-x86_64
OVMF    ?=

CFLAGS  := --target=x86_64-elf -ffreestanding -fno-pie -fno-stack-protector \
           -mno-red-zone -mno-mmx -mno-sse -mno-sse2 -mno-80387 \
           -mcmodel=kernel -O2 -Wall -Wextra -Werror \
           -DOPENETD_VERSION="\"$(VERSION)\"" -Iinclude -MMD -MP
LDFLAGS := -m elf_x86_64 -T linker.ld -nostdlib -z max-page-size=0x1000

BUILD      := build
ISO_ROOT   := iso_root
KERNEL_ELF := $(BUILD)/kernel.elf
ISO_IMG    := $(BUILD)/$(PROJECT)-$(VERSION).iso
DISK_IMG   := $(BUILD)/disk.img

C_SOURCES := \
	kernel/kernel.c \
	kernel/gdt.c \
	kernel/idt.c \
	kernel/pic.c \
	kernel/shell.c \
	kernel/blackbox.c \
	kernel/heartbeat.c \
	kernel/fault.c \
	kernel/tty.c \
	drivers/font.c \
	drivers/vbe.c \
	drivers/pit.c \
	drivers/keyboard.c \
	drivers/ata.c \
	fs/etdfs.c \
	arch/i386/commands.c

ASM_SOURCES := \
	kernel/entry.asm \
	kernel/isr.asm

OBJ_FILES := $(patsubst %.c,$(BUILD)/%.o,$(C_SOURCES)) \
             $(patsubst %.asm,$(BUILD)/%.o,$(ASM_SOURCES))
DEP_FILES := $(OBJ_FILES:.o=.d)
-include $(DEP_FILES)

.PHONY: all version check-tools check-sources rebuild stage iso disk run-iso run-uefi debug clean

all: iso disk

version:
	@echo "$(PROJECT) $(VERSION)"

check-tools:
	@command -v $(CC) >/dev/null 2>&1 || { echo "[ERROR] Missing compiler: $(CC). Install LLVM/clang with x86_64-elf support."; exit 1; }
	@command -v $(LD) >/dev/null 2>&1 || { echo "[ERROR] Missing linker: $(LD). Install LLVM/lld."; exit 1; }
	@command -v $(NASM) >/dev/null 2>&1 || { echo "[ERROR] Missing assembler: $(NASM). Install nasm."; exit 1; }
	@command -v $(XORRISO) >/dev/null 2>&1 || { echo "[ERROR] Missing ISO tool: $(XORRISO). Install xorriso."; exit 1; }

check-sources:
	@for f in $(C_SOURCES) $(ASM_SOURCES) linker.ld boot/limine.conf; do \
		if [ ! -f "$$f" ]; then echo "[ERROR] Missing bare-metal source file: $$f"; exit 1; fi; \
	done
	@for f in $(ISO_ROOT)/boot/limine/limine-bios-cd.bin $(ISO_ROOT)/boot/limine/limine-uefi-cd.bin; do \
		if [ ! -f "$$f" ]; then echo "[ERROR] Missing Limine binary: $$f"; exit 1; fi; \
	done

rebuild: clean all

$(BUILD):
	@mkdir -p $(BUILD)/kernel $(BUILD)/drivers $(BUILD)/fs $(BUILD)/arch/i386

$(BUILD)/%.o: %.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.asm | $(BUILD)
	$(NASM) -f elf64 $< -o $@

$(KERNEL_ELF): check-tools check-sources $(OBJ_FILES) linker.ld
	$(LD) $(LDFLAGS) $(OBJ_FILES) -o $@

stage: $(KERNEL_ELF) boot/limine.conf
	@mkdir -p $(ISO_ROOT)/boot $(ISO_ROOT)/boot/limine $(ISO_ROOT)/EFI/BOOT
	cp $(KERNEL_ELF) $(ISO_ROOT)/boot/kernel.elf
	cp boot/limine.conf $(ISO_ROOT)/boot/limine/limine.conf

iso: check-tools check-sources stage disk
	$(XORRISO) -as mkisofs \
		-b boot/limine/limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISO_ROOT) -o $(ISO_IMG)

disk: | $(BUILD)
	@if [ ! -f $(DISK_IMG) ]; then \
		dd if=/dev/zero of=$(DISK_IMG) bs=1M count=10 2>/dev/null; \
		echo "Created empty 10MB $(DISK_IMG)"; \
	fi

run-iso: iso
	@command -v $(QEMU) >/dev/null 2>&1 || { echo "[ERROR] Missing emulator: $(QEMU)."; exit 1; }
	$(QEMU) -cdrom $(ISO_IMG) \
		-drive file=$(DISK_IMG),format=raw,if=ide,index=1,media=disk \
		-vga std -m 128M

run-uefi: check-tools check-sources stage disk
	@command -v $(QEMU) >/dev/null 2>&1 || { echo "[ERROR] Missing emulator: $(QEMU)."; exit 1; }
	@if [ -z "$(OVMF)" ]; then echo "[ERROR] Set OVMF=/path/to/OVMF.fd for UEFI boot."; exit 1; fi
	$(QEMU) -drive if=pflash,format=raw,readonly=on,file=$(OVMF) \
		-drive file=fat:rw:$(ISO_ROOT),format=raw \
		-drive file=$(DISK_IMG),format=raw,if=ide,index=1,media=disk \
		-vga std -m 128M

debug: iso
	@command -v $(QEMU) >/dev/null 2>&1 || { echo "[ERROR] Missing emulator: $(QEMU)."; exit 1; }
	$(QEMU) -cdrom $(ISO_IMG) \
		-drive file=$(DISK_IMG),format=raw,if=ide,index=1,media=disk \
		-vga std -m 128M -no-reboot -no-shutdown -d int,cpu_reset -D qemu.log

clean:
	rm -rf $(BUILD) $(ISO_ROOT)/boot/kernel.elf qemu.log
