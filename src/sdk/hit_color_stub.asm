; Aetherium Hit Color mid-function detour stubs (x64 MASM)
;
; MinHook installs a 5-byte JMP at each extracted ActorRender site to these
; stubs. Each stub saves every GPR, RFLAGS and XMM0-XMM15 into
; HitColorRegisters (0x180 bytes at [rsp+0x20], preceded by 0x20 bytes of
; shadow space; 0x1A8 bytes are allocated in total so the stack stays
; 16-byte aligned before the callback call), calls the C++ callback, restores
; the complete machine state and tail-jumps to MinHook's trampoline (which
; relocates the overwritten original instructions and resumes the game
; exactly where it left off).

option casemap:none

EXTERN HitColor_OnOverlayActor:PROC
EXTERN HitColor_OnOverlayColor:PROC
EXTERN HitColor_OnOverlayStore:PROC
EXTERN g_TrampolineOverlayActor:QWORD
EXTERN g_TrampolineOverlayColor:QWORD
EXTERN g_TrampolineOverlayStore:QWORD

PUBLIC HitColor_OverlayActorStub
PUBLIC HitColor_OverlayColorStub
PUBLIC HitColor_OverlayStoreStub

SAVE_CONTEXT MACRO
    ; Entry RSP is 8 mod 16 (call pushed the return address). Subtract 1A8h
    ; (0x20 shadow + 0x180 register frame + 8-byte alignment pad) so RSP is
    ; 16-byte aligned right before calling the C++ callback.
    sub rsp, 1A8h
    mov qword ptr [rsp+20h], rax
    mov qword ptr [rsp+28h], rbx
    mov qword ptr [rsp+30h], rcx
    mov qword ptr [rsp+38h], rdx
    mov qword ptr [rsp+40h], rsi
    mov qword ptr [rsp+48h], rdi
    mov qword ptr [rsp+50h], rbp
    mov qword ptr [rsp+58h], r8
    mov qword ptr [rsp+60h], r9
    mov qword ptr [rsp+68h], r10
    mov qword ptr [rsp+70h], r11
    mov qword ptr [rsp+78h], r12
    mov qword ptr [rsp+80h], r13
    mov qword ptr [rsp+88h], r14
    mov qword ptr [rsp+90h], r15
    pushfq
    pop rax
    mov qword ptr [rsp+98h], rax
    movdqu oword ptr [rsp+0A0h], xmm0
    movdqu oword ptr [rsp+0B0h], xmm1
    movdqu oword ptr [rsp+0C0h], xmm2
    movdqu oword ptr [rsp+0D0h], xmm3
    movdqu oword ptr [rsp+0E0h], xmm4
    movdqu oword ptr [rsp+0F0h], xmm5
    movdqu oword ptr [rsp+100h], xmm6
    movdqu oword ptr [rsp+110h], xmm7
    movdqu oword ptr [rsp+120h], xmm8
    movdqu oword ptr [rsp+130h], xmm9
    movdqu oword ptr [rsp+140h], xmm10
    movdqu oword ptr [rsp+150h], xmm11
    movdqu oword ptr [rsp+160h], xmm12
    movdqu oword ptr [rsp+170h], xmm13
    movdqu oword ptr [rsp+180h], xmm14
    movdqu oword ptr [rsp+190h], xmm15
ENDM

RESTORE_CONTEXT MACRO
    movdqu xmm0, oword ptr [rsp+0A0h]
    movdqu xmm1, oword ptr [rsp+0B0h]
    movdqu xmm2, oword ptr [rsp+0C0h]
    movdqu xmm3, oword ptr [rsp+0D0h]
    movdqu xmm4, oword ptr [rsp+0E0h]
    movdqu xmm5, oword ptr [rsp+0F0h]
    movdqu xmm6, oword ptr [rsp+100h]
    movdqu xmm7, oword ptr [rsp+110h]
    movdqu xmm8, oword ptr [rsp+120h]
    movdqu xmm9, oword ptr [rsp+130h]
    movdqu xmm10, oword ptr [rsp+140h]
    movdqu xmm11, oword ptr [rsp+150h]
    movdqu xmm12, oword ptr [rsp+160h]
    movdqu xmm13, oword ptr [rsp+170h]
    movdqu xmm14, oword ptr [rsp+180h]
    movdqu xmm15, oword ptr [rsp+190h]
    mov rax, qword ptr [rsp+98h]
    push rax
    popfq
    mov rax, qword ptr [rsp+20h]
    mov rbx, qword ptr [rsp+28h]
    mov rcx, qword ptr [rsp+30h]
    mov rdx, qword ptr [rsp+38h]
    mov rsi, qword ptr [rsp+40h]
    mov rdi, qword ptr [rsp+48h]
    mov rbp, qword ptr [rsp+50h]
    mov r8, qword ptr [rsp+58h]
    mov r9, qword ptr [rsp+60h]
    mov r10, qword ptr [rsp+68h]
    mov r11, qword ptr [rsp+70h]
    mov r12, qword ptr [rsp+78h]
    mov r13, qword ptr [rsp+80h]
    mov r14, qword ptr [rsp+88h]
    mov r15, qword ptr [rsp+90h]
    add rsp, 1A8h
ENDM

.code

HitColor_OverlayActorStub PROC
    SAVE_CONTEXT
    lea rcx, [rsp+20h]
    call HitColor_OnOverlayActor
    RESTORE_CONTEXT
    jmp qword ptr [g_TrampolineOverlayActor]
HitColor_OverlayActorStub ENDP

HitColor_OverlayColorStub PROC
    SAVE_CONTEXT
    lea rcx, [rsp+20h]
    call HitColor_OnOverlayColor
    RESTORE_CONTEXT
    jmp qword ptr [g_TrampolineOverlayColor]
HitColor_OverlayColorStub ENDP

HitColor_OverlayStoreStub PROC
    SAVE_CONTEXT
    lea rcx, [rsp+20h]
    call HitColor_OnOverlayStore
    RESTORE_CONTEXT
    jmp qword ptr [g_TrampolineOverlayStore]
HitColor_OverlayStoreStub ENDP

END
