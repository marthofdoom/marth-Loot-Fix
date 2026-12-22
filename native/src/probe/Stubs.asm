; Observer stubs for the patched seats.
;
; Each stub saves every volatile register, hands the values to SwlObserve, restores them and jumps to the
; original code. Arguments on the stack, the return address and the result are never touched, so a stub
; needs no knowledge of the function's signature. The stubs carry unwind data, so a crash report can walk
; through them.
;
; Context layout (struct StubContext in Probes.h), at rsp+20h:
;   +00 rax  +08 rcx  +10 rdx  +18 r8  +20 r9  +28 r10  +30 r11  +38 rsp at entry  +40 xmm0..xmm5

EXTERN SwlObserve:PROC
EXTERN g_swlNext:QWORD

.code

OBSERVE MACRO index
SwlStub&index PROC FRAME
	sub	rsp, 0C8h
	.allocstack 0C8h
	.endprolog
	mov	[rsp+20h], rax
	mov	[rsp+28h], rcx
	mov	[rsp+30h], rdx
	mov	[rsp+38h], r8
	mov	[rsp+40h], r9
	mov	[rsp+48h], r10
	mov	[rsp+50h], r11
	lea	rax, [rsp+0C8h]
	mov	[rsp+58h], rax
	movaps	[rsp+60h], xmm0
	movaps	[rsp+70h], xmm1
	movaps	[rsp+80h], xmm2
	movaps	[rsp+90h], xmm3
	movaps	[rsp+0A0h], xmm4
	movaps	[rsp+0B0h], xmm5
	lea	rcx, [rsp+20h]
	mov	edx, index
	call	SwlObserve
	movaps	xmm0, [rsp+60h]
	movaps	xmm1, [rsp+70h]
	movaps	xmm2, [rsp+80h]
	movaps	xmm3, [rsp+90h]
	movaps	xmm4, [rsp+0A0h]
	movaps	xmm5, [rsp+0B0h]
	mov	rax, [rsp+20h]
	mov	rcx, [rsp+28h]
	mov	rdx, [rsp+30h]
	mov	r8, [rsp+38h]
	mov	r9, [rsp+40h]
	mov	r10, [rsp+48h]
	mov	r11, [rsp+50h]
	add	rsp, 0C8h
	jmp	qword ptr [g_swlNext + index*8]
SwlStub&index ENDP
ENDM

i = 0
REPT 17
	OBSERVE %i
	i = i + 1
ENDM

.const
PUBLIC g_swlStubs
g_swlStubs LABEL QWORD
STUBPTR MACRO index
	DQ	SwlStub&index
ENDM
i = 0
REPT 17
	STUBPTR %i
	i = i + 1
ENDM

END
