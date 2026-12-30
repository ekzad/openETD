[BITS 16]
[ORG 0x7C00]

start:
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00
    sti

    mov [boot_drive], dl

    ; Print Stage 1 banner via BIOS teletype (pre-framebuffer init)
    mov si, msg_loading
    call print_str

    ; Use BIOS INT 13h Extensions (LBA) to load Stage 2 (8 sectors at LBA 1 -> 0x0000:0x7E00)
    mov si, dap
    mov ah, 0x42
    mov dl, [boot_drive]
    int 0x13
    jc disk_error

    ; Jump to Stage 2, passing boot_drive in DL
    mov dl, [boot_drive]
    jmp 0x0000:0x7E00

disk_error:
    mov si, msg_err
    call print_str
.halt:
    cli
    hlt
    jmp .halt

print_str:
    lodsb
    or al, al
    jz .done
    mov ah, 0x0E
    int 0x10
    jmp print_str
.done:
    ret

boot_drive: db 0
msg_loading: db "MaviSYS Stage1...", 13, 10, 0
msg_err:     db "MBR Disk Read Error!", 13, 10, 0

align 4
dap:
    db 0x10             ; size of DAP (16 bytes)
    db 0                ; unused
    dw 8                ; number of sectors to read (4 KB Stage 2)
    dw 0x7E00           ; offset
    dw 0x0000           ; segment
    dq 1                ; starting LBA (Sector 1)

times 510 - ($ - $$) db 0
dw 0xAA55
