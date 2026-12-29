# CMI hardware layer: CPUID / RDTSC, Windows x64 ABI (MinGW, GNU as)
# RCX = arg1, RDX = arg2, R8 = arg3. 32-byte shadow space is provided by the C caller.

.intel_syntax noprefix
.text

# void cmi_cpuid(unsigned leaf, unsigned sub, unsigned out[4]);
# EAX=leaf, ECX=sub, R8=output pointer. RBX is callee-saved.
.globl cmi_cpuid
cmi_cpuid:
    push    rbx
    mov     eax, ecx
    mov     ecx, edx
    cpuid
    mov     DWORD PTR [r8],      eax
    mov     DWORD PTR [r8 + 4],  ebx
    mov     DWORD PTR [r8 + 8],  ecx
    mov     DWORD PTR [r8 + 12], edx
    pop     rbx
    ret

# unsigned long long cmi_rdtsc(void);
.globl cmi_rdtsc
cmi_rdtsc:
    rdtsc
    shl     rdx, 32
    or      rax, rdx
    ret
