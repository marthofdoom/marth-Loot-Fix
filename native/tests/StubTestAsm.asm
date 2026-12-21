; Helpers for StubTest.cpp.
EXTERN g_before:QWORD
EXTERN g_after:QWORD
EXTERN SwlObserveChecked:PROC

.code

; Dummy "game function". Starts with the same 5 bytes as many real seats: mov [rsp+18h], rbx
; Records every volatile register, rsp, the return address and the fifth and ninth arguments in g_after.
TestTarget PROC FRAME
	db	48h, 89h, 5Ch, 24h, 18h
	push	rbx
	.pushreg rbx
	.endprolog
	push	rax
	lea	rbx, g_after
	mov	[rbx+00h], rax
	mov	[rbx+08h], rcx
	mov	[rbx+10h], rdx
	mov	[rbx+18h], r8
	mov	[rbx+20h], r9
	mov	[rbx+28h], r10
	mov	[rbx+30h], r11
	lea	rax, [rsp+10h]
	mov	[rbx+38h], rax
	mov	rax, [rsp+10h]
	mov	[rbx+40h], rax
	mov	rax, [rsp+10h+28h]
	mov	[rbx+48h], rax
	mov	rax, [rsp+10h+48h]
	mov	[rbx+50h], rax
	movups	[rbx+60h], xmm0
	movups	[rbx+70h], xmm1
	movups	[rbx+80h], xmm2
	movups	[rbx+90h], xmm3
	movups	[rbx+0A0h], xmm4
	movups	[rbx+0B0h], xmm5
	pop	rax
	pop	rbx
	mov	rax, 1122334455667788h
	ret
TestTarget ENDP

; rcx = address to call. Loads g_before into every volatile register, passes nine arguments, returns rax.
TestCall PROC FRAME
	push	rbx
	.pushreg rbx
	sub	rsp, 50h
	.allocstack 50h
	.endprolog
	mov	rbx, rcx
	mov	qword ptr [rsp+20h], 5555h
	mov	qword ptr [rsp+28h], 6666h
	mov	qword ptr [rsp+30h], 7777h
	mov	qword ptr [rsp+38h], 8888h
	mov	qword ptr [rsp+40h], 9999h
	lea	rax, g_before
	movups	xmm0, [rax+60h]
	movups	xmm1, [rax+70h]
	movups	xmm2, [rax+80h]
	movups	xmm3, [rax+90h]
	movups	xmm4, [rax+0A0h]
	movups	xmm5, [rax+0B0h]
	mov	rcx, [rax+08h]
	mov	rdx, [rax+10h]
	mov	r8, [rax+18h]
	mov	r9, [rax+20h]
	mov	r10, [rax+28h]
	mov	r11, [rax+30h]
	mov	rax, [rax]
	call	rbx
	add	rsp, 50h
	pop	rbx
	ret
TestCall ENDP

; Stands in for the plugin's observer: runs the checks, then destroys every volatile register.
SwlObserve PROC FRAME
	sub	rsp, 28h
	.allocstack 28h
	.endprolog
	call	SwlObserveChecked
	mov	rax, -1
	mov	rcx, rax
	mov	rdx, rax
	mov	r8, rax
	mov	r9, rax
	mov	r10, rax
	mov	r11, rax
	pcmpeqd	xmm0, xmm0
	movaps	xmm1, xmm0
	movaps	xmm2, xmm0
	movaps	xmm3, xmm0
	movaps	xmm4, xmm0
	movaps	xmm5, xmm0
	add	rsp, 28h
	ret
SwlObserve ENDP

END
