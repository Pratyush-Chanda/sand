; boot.asm - Multiboot1 entry, 32-bit -> long mode, plus trap stubs
bits 32

section .multiboot
align 4
    dd 0x1BADB002              ; magic
    dd 0                       ; flags
    dd -0x1BADB002             ; checksum

section .text
global _start
extern kmain
extern trap_handler

_start:
    cli
    mov [mb_info_ptr], ebx     ; multiboot info (modules = initrd)
    mov esp, stack_top

    ; zero the 3 page-table pages
    mov edi, pml4
    xor eax, eax
    mov ecx, (4096*3)/4
    rep stosd

    ; PML4[0] -> PDPT[0] -> PD  (all with U bit; leaf pages decide)
    mov eax, pdpt
    or  eax, 7
    mov [pml4], eax
    mov eax, pd
    or  eax, 7
    mov [pdpt], eax
    mov eax, pd1
    or  eax, 7
    mov [pdpt+8], eax
    mov eax, pd2
    or  eax, 7
    mov [pdpt+16], eax
    mov eax, pd3
    or  eax, 7
    mov [pdpt+24], eax

    ; PD: identity-map 4 GiB with 2 MiB pages (4 PDs = 512 entries each)
    mov edi, pd
    mov eax, 0x83              ; present | writable | PS
    mov ecx, 2048
.fill:
    mov [edi], eax
    add eax, 0x200000
    add edi, 8
    loop .fill

    mov eax, cr4
    or  eax, 1 << 5            ; PAE
    mov cr4, eax
    mov eax, pml4
    mov cr3, eax
    mov ecx, 0xC0000080        ; EFER
    rdmsr
    or  eax, 1 << 8            ; LME
    wrmsr
    mov eax, cr0
    or  eax, 1 << 31           ; PG
    mov cr0, eax

    lgdt [gdt_ptr]
    push dword 0x08
    push dword long_mode
    retf

bits 64
long_mode:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    mov esp, stack_top
    call kmain
.hang:
    cli
    hlt
    jmp .hang

; ---- trap stubs --------------------------------------------------------
%macro ISR_NOERR 1
isr %+ %1:
    push 0
    push %1
    jmp isr_common
%endmacro
%macro ISR_ERR 1
isr %+ %1:
    push %1
    jmp isr_common
%endmacro

%assign i 0
%rep 48
  %if i==8 || i==10 || i==11 || i==12 || i==13 || i==14 || i==17 || i==21 || i==29 || i==30
    ISR_ERR i
  %else
    ISR_NOERR i
  %endif
  %assign i i+1
%endrep

global isr_syscall
isr_syscall:
    push 0
    push 0x80
    jmp isr_common

; `syscall` instruction entry (Linux personality). The CPU leaves the user rip in rcx and the
; user rflags in r11; we build the same frame an interrupt would, so the common path (and
; iretq on the way out) is shared. rcx/r11 are clobbered by `syscall` by definition.
global isr_syscall_insn
isr_syscall_insn:
    mov [rel saved_user_rsp], rsp
    lea rsp, [rel stack_top]
    push qword 0x1B                ; ss
    push qword [rel saved_user_rsp]
    push r11                       ; rflags
    push qword 0x23                ; cs
    push rcx                       ; rip
    push qword 0                   ; error code
    push qword 0x81                ; vector
    jmp isr_common

isr_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp
    call trap_handler          ; returns frame to resume in rax
    mov rdi, rax
    ; fallthrough

global restore_and_iret
restore_and_iret:              ; rdi = struct regs*
    mov rsp, rdi
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16                ; vector + error code
    iretq

section .rodata
global isr_table
align 8
isr_table:
%assign i 0
%rep 48
    dq isr %+ i
  %assign i i+1
%endrep

align 8
gdt:
    dq 0
    dq 0x00AF9A000000FFFF      ; 0x08 64-bit code
    dq 0x00CF92000000FFFF      ; 0x10 data
gdt_end:
gdt_ptr:
    dw gdt_end - gdt - 1
    dd gdt

section .bss
alignb 4096
saved_user_rsp: resq 1
global pd
global pd1
global pd2
global pd3
global pml4
global mb_info_ptr
mb_info_ptr: resd 1
alignb 4096
pml4:  resb 4096
pdpt:  resb 4096
pd:    resb 4096
pd1:   resb 4096
pd2:   resb 4096
pd3:   resb 4096
alignb 16
global stack_top
stack_bottom: resb 16384
stack_top:
