; JUNK BOOTLOADER !!!!!!!!!! FORGET THIS FILE EVER HAVING EXISTED.

; legacy mavisys bootloader - BIOS
; ! : kernel used to be called mavisys. thats why some parts have a 'mavisys' comment, the logo is also a retro, 1990s type operating system logo
; this bootloader didnt cut it though, too simple for modern stuff. had to shelf it


[BITS 16]
[ORG 0x7E00]

%define BOOT_INFO_ADDR   0x0500
%define LOGO_LOAD_SEG    0x1000      ; 0x10000 physical (64 KB = 65536 bytes -> 0x10000..0x1FFFF)
%define PAL_LOAD_SEG     0x2000      ; 0x20000 physical (1 KB  = 1024 bytes  -> 0x20000..0x203FF)
%define KERN_LOAD_SEG    0x2100      ; 0x21000 physical (64 KB = 65536 bytes -> 0x21000..0x30FFF)

stage2_start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti

    mov [boot_drive], dl

    mov si, msg_s2
    call print16

    ; Enable Fast A20
    in al, 0x92
    test al, 2
    jnz .a20_done
    or al, 2
    and al, 0xFE
    out 0x92, al
.a20_done:

    ; 1. Load logo.bin (64 KB = 128 sectors from LBA 9) to 0x1000:0000 (0x10000)
    ;    Note: INT 13h AH=42h works safest in <=64-sector chunks on some BIOSes
    mov word [dap_count], 64
    mov word [dap_off],   0x0000
    mov word [dap_seg],   LOGO_LOAD_SEG
    mov dword [dap_lba],  9
    call read_sectors

    mov word [dap_count], 64
    mov word [dap_off],   0x8000
    mov word [dap_seg],   LOGO_LOAD_SEG
    mov dword [dap_lba],  73
    call read_sectors

    ; 2. Load pallete.bin (1 KB = 2 sectors from LBA 137) to 0x2000:0000 (0x20000)
    mov word [dap_count], 2
    mov word [dap_off],   0x0000
    mov word [dap_seg],   PAL_LOAD_SEG
    mov dword [dap_lba],  137
    call read_sectors

    ; 3. Load kernel.raw (64 KB = 128 sectors from LBA 139) to 0x2100:0000 (0x21000)
    mov word [dap_count], 64
    mov word [dap_off],   0x0000
    mov word [dap_seg],   KERN_LOAD_SEG
    mov dword [dap_lba],  139
    call read_sectors

    mov word [dap_count], 64
    mov word [dap_off],   0x8000
    mov word [dap_seg],   KERN_LOAD_SEG
    mov dword [dap_lba],  203
    call read_sectors

    ; 4. Setup VBE Linear Framebuffer (800x600, 32bpp or 24bpp)
    call setup_vbe

    ; 5. Enter 32-bit Protected Mode
    cli
    lgdt [gdt_descriptor]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp 0x08:pm_entry

read_sectors:
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc .err
    ret
.err:
    mov si, msg_read_err
    call print16
    cli
    hlt

print16:
    lodsb
    or al, al
    jz .done
    mov ah, 0x0E
    int 0x10
    jmp print16
.done:
    ret

; Find best 800x600x32 (or 24bpp fallback) VBE mode with Linear Framebuffer
setup_vbe:
    mov ax, 0x4F00
    mov di, vbe_info_block
    mov dword [di], 'VBE2'
    int 0x10
    cmp ax, 0x004F
    jne .vbe_fail

    mov ax, [vbe_info_block + 16]
    mov fs, ax
    mov si, [vbe_info_block + 14]

.mode_loop:
    mov cx, [fs:si]
    cmp cx, 0xFFFF
    je .vbe_fail
    add si, 2

    push si
    push fs
    mov ax, 0x4F01
    mov di, vbe_mode_info
    int 0x10
    pop fs
    pop si
    cmp ax, 0x004F
    jne .mode_loop

    ; Bit 0 (supported) + Bit 7 (linear framebuffer) = 0x81
    mov ax, [vbe_mode_info]
    and ax, 0x0081
    cmp ax, 0x0081
    jne .mode_loop

    ; Match 800x600 and >=24 bpp
    cmp word [vbe_mode_info + 18], 800
    jne .mode_loop
    cmp word [vbe_mode_info + 20], 600
    jne .mode_loop
    mov al, [vbe_mode_info + 25]
    cmp al, 32
    je .mode_ok
    cmp al, 24
    je .mode_ok
    jmp .mode_loop

.mode_ok:
    mov [selected_mode], cx
    mov bx, cx
    or bx, 0x4000               ; Request Linear Framebuffer
    mov ax, 0x4F02
    int 0x10
    cmp ax, 0x004F
    jne .vbe_fail

    ; Populate BootInfo struct at 0x0500
    mov eax, [vbe_mode_info + 40]
    mov [BOOT_INFO_ADDR + 0], eax       ; framebuffer physical address
    mov dword [BOOT_INFO_ADDR + 4], 800 ; width
    mov dword [BOOT_INFO_ADDR + 8], 600 ; height
    movzx eax, word [vbe_mode_info + 16]
    mov [BOOT_INFO_ADDR + 12], eax      ; pitch (bytes per scanline)
    movzx eax, byte [vbe_mode_info + 25]
    mov [BOOT_INFO_ADDR + 16], eax      ; bpp (24 or 32)
    ret

.vbe_fail:
    mov si, msg_vbe_err
    call print16
    cli
    hlt

boot_drive:    db 0
selected_mode: dw 0
msg_s2:        db "MaviSYS Stage2...", 13, 10, 0
msg_read_err:  db "Stage2 Disk Error!", 13, 10, 0
msg_vbe_err:   db "VBE 800x600 LFB Unavailable!", 13, 10, 0

align 4
dap:
    db 0x10
    db 0
dap_count: dw 0
dap_off:   dw 0
dap_seg:   dw 0
dap_lba:   dq 0

align 8
gdt_start:
    dq 0x0000000000000000           ; Null descriptor
    dq 0x00CF9A000000FFFF           ; Code 0x08: base 0, limit 4GB, 32-bit RX
    dq 0x00CF92000000FFFF           ; Data 0x10: base 0, limit 4GB, 32-bit RW
gdt_end:

gdt_descriptor:
    dw gdt_end - gdt_start - 1
    dd gdt_start

; =====================================================================
; 32-BIT PROTECTED MODE
; =====================================================================
[BITS 32]
pm_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x00090000

    ; 1. Copy kernel.raw from 0x21000 to 0x00100000 (64 KB = 16384 dwords)
    mov esi, 0x00021000
    mov edi, 0x00100000
    mov ecx, 16384
    rep movsd

    ; 2. Clear Linear Framebuffer to dark background (#101216)
    mov edi, [BOOT_INFO_ADDR + 0]
    mov eax, [BOOT_INFO_ADDR + 12]  ; pitch
    imul eax, 600
    shr eax, 2                      ; total dwords in framebuffer
    mov ecx, eax
    mov eax, 0x00101216
    rep stosd

    ; 3. Compute bytes-per-pixel (3 or 4) into [bytes_pp]
    mov eax, [BOOT_INFO_ADDR + 16]
    shr eax, 3
    mov [bytes_pp], eax

    ; 4. Render 320x300 Splash Screen centered on 800x600 framebuffer
    ;    Center X = (800 - 320) / 2 = 240
    ;    Center Y = (600 - 300) / 2 = 150
    mov esi, 0x00010000             ; ESI = logo.bin pixel index pointer
    mov ebx, 0x00020000             ; EBX = pallete.bin base (256 * 3 RGB)
    mov edi, [BOOT_INFO_ADDR + 0]   ; EDI = LFB base

    ; Advance EDI to row 150, col 240
    mov eax, 150
    imul eax, [BOOT_INFO_ADDR + 12]
    add edi, eax
    mov eax, 240
    imul eax, [bytes_pp]
    add edi, eax

    xor ecx, ecx                    ; ECX = y (0..299)
.splash_y:
    cmp ecx, 300
    jge .splash_done
    push edi
    push ecx

    xor ecx, ecx                    ; ECX = x (0..319)
.splash_x:
    cmp ecx, 320
    jge .splash_next_row

    ; Guard against reading past 64KB (65536 bytes) logo.bin buffer
    cmp esi, 0x00020000
    jge .draw_fallback

    movzx eax, byte [esi]           ; palette index 0..255
    inc esi

    ; Lookup RGB in pallete.bin: offset = index * 3
    lea eax, [eax + eax * 2]        ; eax = index * 3
    movzx ebp, byte [ebx + eax]     ; R
    shl ebp, 16
    movzx edx, byte [ebx + eax + 1] ; G
    shl edx, 8
    or ebp, edx
    movzx edx, byte [ebx + eax + 2] ; B
    or ebp, edx

    ; Store 24-bit (B, G, R) + optional 4th byte (0x00)
    mov [edi], ebp                  ; works for 32bpp; for 24bpp next pixel overwrites byte 3
    jmp .advance_x

.draw_fallback:
    mov dword [edi], 0x00101216

.advance_x:
    add edi, [bytes_pp]
    inc ecx
    jmp .splash_x

.splash_next_row:
    pop ecx
    pop edi
    add edi, [BOOT_INFO_ADDR + 12]  ; next scanline
    inc ecx
    jmp .splash_y

.splash_done:
    ; Draw a crisp 1px gray frame around the 320x300 splash area so bounds are always visible
    ; Top & bottom edges at y=149 and y=450, x=239..560
    mov edi, [BOOT_INFO_ADDR + 0]
    mov eax, 149
    imul eax, [BOOT_INFO_ADDR + 12]
    add edi, eax
    mov eax, 239
    imul eax, [bytes_pp]
    add edi, eax
    mov ecx, 322
.top_border:
    mov dword [edi], 0x00888888
    add edi, [bytes_pp]
    loop .top_border

    mov edi, [BOOT_INFO_ADDR + 0]
    mov eax, 450
    imul eax, [BOOT_INFO_ADDR + 12]
    add edi, eax
    mov eax, 239
    imul eax, [bytes_pp]
    add edi, eax
    mov ecx, 322
.bot_border:
    mov dword [edi], 0x00888888
    add edi, [bytes_pp]
    loop .bot_border

    ; Hardware PIT Channel 2 exact 2.0-second delay (40 x 50ms ticks)
    ; Independent of host CPU speed so QEMU never skips past the splash screen!
    mov ecx, 40
.pit_wait_loop:
    push ecx
    ; Gate speaker/PIT2: enable gate (bit 0 = 1), disable speaker output (bit 1 = 0)
    in al, 0x61
    and al, 0xFC
    or al, 0x01
    out 0x61, al

    ; Program PIT Channel 2, mode 0 (interrupt on terminal count), binary
    ; 50 ms at 1,193,182 Hz = 59,659 ticks (0xE90B)
    mov al, 0xB0
    out 0x43, al
    mov al, 0x0B
    out 0x42, al
    mov al, 0xE9
    out 0x42, al

.pit_poll:
    in al, 0x61
    test al, 0x20                   ; Bit 5 = PIT2 output high when count reaches 0
    jz .pit_poll

    pop ecx
    loop .pit_wait_loop

    ; Jump to kernel_main entry stub at 0x00100000 with BootInfo* in EAX
    mov eax, BOOT_INFO_ADDR
    jmp 0x08:0x00100000

align 4
bytes_pp:       dd 4
vbe_info_block: times 512 db 0
vbe_mode_info:  times 256 db 0

