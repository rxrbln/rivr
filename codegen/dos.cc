// rivr - DOS executables (i386-dos): an MZ stub and after it the program as
// a static ELF image. The stub (16-bit code) opens its file, finds a DPMI
// 0.9 host (or starts CWSDPMI.EXE from the current directory), enters
// protected mode, loads the image's segments into extended memory and calls
// its entry through flat 4 GiB segments, whose base puts the image at 1 MiB,
// the address it is linked for, with 512 KiB of stack below it.
// References: Microsoft MS-DOS Programmer's Reference, DPMI Specification 0.9
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "codegen/link.h"

// The stub's segment: its code (from the file's byte 32 on), at HDR = 0x400
// the ELF headers, at BUF = 0x800 the transfer buffer of BUFSZ = 0x8000
// bytes, then its stack to 0x9000. The words it leaves the program at INFO
// (0xfffe0, also its first esp): the segments' base, the buffer's
// address and real mode segment, the PSP's and the environment's address
const u32 DOS_STUB = 1024;  // the image's place in the file
static const u8 mzHeader[] = {
    'M', 'Z', 0, 0, DOS_STUB / 512, 0, 0, 0, 2, 0,  // whole pages, no relocations, 2 header paragraphs
    0xc2, 0x08, 0xc2, 0x08,                         // paragraphs after the code: at least, at most
    0, 0, 0, 0x90, 0, 0, 0, 0, 0, 0, 28, 0, 0, 0,   // ss:sp, checksum, cs:ip, relocations' place
    0, 0, 0, 0};
static const char stub[] =
    "\xfc"                                  // start: cld
    "\x0e"                                  // push cs
    "\x1f"                                  // pop ds
    "\x8c\x06\xd4\x02"                      // mov [psp], es
    "\x26\xa1\x2c\x00"                      // mov ax, [es:0x2c]
    "\x8e\xc0"                              // mov es, ax
    "\x31\xff"                              // xor di, di
    "\x31\xc0"                              // xor ax, ax
    "\xb9\xff\xff"                          // mov cx, 0xffff
    "\xf2\xae"                              // env: repne scasb
    "\xae"                                  // scasb
    "\x75\xfb"                              // jne env
    "\x47"                                  // inc di
    "\x47"                                  // inc di
    "\x89\xfa"                              // mov dx, di
    "\x06"                                  // push es
    "\x1f"                                  // pop ds
    "\xb8\x00\x3d"                          // mov ax, 0x3d00
    "\xcd\x21"                              // int 0x21
    "\x0e"                                  // push cs
    "\x1f"                                  // pop ds
    "\x0e"                                  // push cs
    "\x07"                                  // pop es
    "\x72\x6d"                              // jc nofile
    "\xa3\x04\x03"                          // mov [regs + 16], ax
    "\x89\xc3"                              // mov bx, ax
    "\xb8\x00\x42"                          // mov ax, 0x4200
    "\x31\xc9"                              // xor cx, cx
    "\xba\x00\x04"                          // mov dx, IMG
    "\xcd\x21"                              // int 0x21
    "\xb4\x3f"                              // mov ah, 0x3f
    "\xb9\x00\x04"                          // mov cx, BUF - HDR
    "\xba\x00\x04"                          // mov dx, HDR
    "\xcd\x21"                              // int 0x21
    "\xe8\x49\x00"                          // call detect
    "\x74\x18"                              // jz host
    "\xba\x26\x03"                          // mov dx, cws
    "\xbb\xe4\x02"                          // mov bx, epb
    "\x8c\x4f\x04"                          // mov [bx + 4], cs
    "\xb8\x00\x4b"                          // mov ax, 0x4b00
    "\xcd\x21"                              // int 0x21
    "\x0e"                                  // push cs
    "\x1f"                                  // pop ds
    "\xe8\x34\x00"                          // call detect
    "\xba\x32\x03"                          // mov dx, mhost
    "\x75\x3a"                              // jnz die
    "\xf6\xc3\x01"                          // host: test bl, 1
    "\xba\x32\x03"                          // mov dx, mhost
    "\x74\x32"                              // jz die
    "\x89\x3e\xe0\x02"                      // mov [entry], di
    "\x8c\x06\xe2\x02"                      // mov [entry + 2], es
    "\x89\xf3"                              // mov bx, si
    "\xb4\x48"                              // mov ah, 0x48
    "\xcd\x21"                              // int 0x21
    "\xba\x63\x03"                          // mov dx, mmem
    "\x72\x1f"                              // jc die
    "\x8e\xc0"                              // mov es, ax
    "\x8c\x0e\xd8\x02"                      // mov [rseg], cs
    "\xb8\x01\x00"                          // mov ax, 1
    "\xff\x1e\xe0\x02"                      // call far [entry]
    "\xba\x32\x03"                          // mov dx, mhost
    "\x72\x0d"                              // jc die
    "\xeb\x25"                              // jmp prot
    "\xb8\x87\x16"                          // detect: mov ax, 0x1687
    "\xcd\x2f"                              // int 0x2f
    "\x85\xc0"                              // test ax, ax
    "\xc3"                                  // ret
    "\xba\x77\x03"                          // nofile: mov dx, mfile
    "\xb4\x09"                              // die: mov ah, 9
    "\xcd\x21"                              // int 0x21
    "\xb8\xff\x4c"                          // mov ax, 0x4cff
    "\xcd\x21"                              // int 0x21
    "\xc7\x06\x08\x03\x63\x03"              // nomem: mov word [regs + 20], mmem
    "\xb8\x00\x09"                          // mov ax, 0x900
    "\xe8\xfa\x01"                          // call dos
    "\xb8\xff\x4c"                          // mov ax, 0x4cff
    "\xcd\x21"                              // int 0x21
    "\x8c\x06\xd6\x02"                      // prot: mov [psel], es
    "\x1e"                                  // push ds
    "\x07"                                  // pop es
    "\x66\x0f\xb7\xe4"                      // movzx esp, sp
    "\x66\x0f\xb7\x0e\x2c\x04"              // movzx ecx, word [HDR + 44]
    "\x66\x8b\x36\x1c\x04"                  // mov esi, [HDR + 28]
    "\x66\x31\xd2"                          // xor edx, edx
    "\x66\x67\x83\xbe\x00\x04\x00\x00\x01"  // ends: cmp dword [esi + HDR], 1
    "\x75\x18"                              // jne ends1
    "\x66\x67\x8b\x86\x08\x04\x00\x00"      // mov eax, [esi + HDR + 8]
    "\x66\x67\x03\x86\x14\x04\x00\x00"      // add eax, [esi + HDR + 20]
    "\x66\x39\xd0"                          // cmp eax, edx
    "\x76\x03"                              // jbe ends1
    "\x66\x89\xc2"                          // mov edx, eax
    "\x66\x83\xc6\x20"                      // ends1: add esi, 32
    "\xe2\xd7"                              // loop ends
    "\x66\x81\xea\x00\x00\x08\x00"          // sub edx, BASE - STACK
    "\x89\xd1"                              // mov cx, dx
    "\x66\xc1\xea\x10"                      // shr edx, 16
    "\x89\xd3"                              // mov bx, dx
    "\xb8\x01\x05"                          // mov ax, 0x501
    "\xcd\x31"                              // int 0x31
    "\x72\x98"                              // jc nomem
    "\x66\xc1\xe3\x10"                      // shl ebx, 16
    "\x89\xcb"                              // mov bx, cx
    "\x66\x81\xeb\x00\x00\x08\x00"          // sub ebx, BASE - STACK
    "\x66\x89\x1e\xdc\x02"                  // mov [base], ebx
    "\x8c\xc9"                              // mov cx, cs
    "\x0f\x02\xc9"                          // lar cx, cx
    "\xc1\xe9\x08"                          // shr cx, 8
    "\x83\xe1\x60"                          // and cx, 0x60
    "\x81\xc9\x9b\xc0"                      // or cx, 0xc09b
    "\xe8\x4b\x01"                          // call desc
    "\x89\x1e\xda\x02"                      // mov [code], bx
    "\x80\xe1\xf7"                          // and cl, 0xf7
    "\xe8\x41\x01"                          // call desc
    "\x8e\xe3"                              // mov fs, bx
    "\x0f\xa0"                              // push fs
    "\x07"                                  // pop es
    "\x8b\x0e\x2c\x04"                      // mov cx, [HDR + 44]
    "\x66\x8b\x36\x1c\x04"                  // mov esi, [HDR + 28]
    "\x66\x67\x83\xbe\x00\x04\x00\x00\x01"  // load: cmp dword [esi + HDR], 1
    "\x0f\x85\x81\x00"                      // jne load2
    "\x51"                                  // push cx
    "\x66\x56"                              // push esi
    "\x66\x67\x8b\xbe\x08\x04\x00\x00"      // mov edi, [esi + HDR + 8]
    "\x66\x67\x8b\x8e\x14\x04\x00\x00"      // mov ecx, [esi + HDR + 20]
    "\x66\x31\xc0"                          // xor eax, eax
    "\x66\x57"                              // push edi
    "\xf3\x67\xaa"                          // a32 rep stosb
    "\x66\x5f"                              // pop edi
    "\x66\x67\x8b\xae\x10\x04\x00\x00"      // mov ebp, [esi + HDR + 16]
    "\x66\x67\x8b\x96\x04\x04\x00\x00"      // mov edx, [esi + HDR + 4]
    "\x66\x81\xc2\x00\x04\x00\x00"          // add edx, IMG
    "\x89\x16\x08\x03"                      // mov [regs + 20], dx
    "\x66\xc1\xea\x10"                      // shr edx, 16
    "\x89\x16\x0c\x03"                      // mov [regs + 24], dx
    "\xb8\x00\x42"                          // mov ax, 0x4200
    "\xe8\x0f\x01"                          // call dos
    "\x66\x85\xed"                          // load1: test ebp, ebp
    "\x74\x33"                              // jz load3
    "\xc7\x06\x0c\x03\x00\x80"              // mov word [regs + 24], BUFSZ
    "\xc7\x06\x08\x03\x00\x08"              // mov word [regs + 20], BUF
    "\xb8\x00\x3f"                          // mov ax, 0x3f00
    "\xe8\xf8\x00"                          // call dos
    "\x66\x0f\xb7\x0e\x10\x03"              // movzx ecx, word [regs + 28]
    "\x66\x85\xc9"                          // test ecx, ecx
    "\x74\x16"                              // jz load3
    "\x66\x39\xe9"                          // cmp ecx, ebp
    "\x76\x03"                              // jbe load4
    "\x66\x89\xe9"                          // mov ecx, ebp
    "\x66\x29\xcd"                          // load4: sub ebp, ecx
    "\x66\xbe\x00\x08\x00\x00"              // mov esi, BUF
    "\xf3\x67\xa4"                          // a32 rep movsb
    "\xeb\xc8"                              // jmp load1
    "\x66\x5e"                              // load3: pop esi
    "\x59"                                  // pop cx
    "\x66\x83\xc6\x20"                      // load2: add esi, 32
    "\x49"                                  // dec cx
    "\x0f\x85\x69\xff"                      // jnz near load
    "\xb8\x00\x3e"                          // mov ax, 0x3e00
    "\xe8\xc5\x00"                          // call dos
    "\x66\xbf\xe0\xff\x0f\x00"              // mov edi, INFO
    "\x66\x8b\x1e\xdc\x02"                  // mov ebx, [base]
    "\x66\x89\xd8"                          // mov eax, ebx
    "\x66\x67\xab"                          // a32 stosd
    "\x66\x0f\xb7\x06\xd8\x02"              // movzx eax, word [rseg]
    "\x66\x50"                              // push eax
    "\x66\xc1\xe0\x04"                      // shl eax, 4
    "\x66\x05\x00\x08\x00\x00"              // add eax, BUF
    "\x66\x29\xd8"                          // sub eax, ebx
    "\x66\x67\xab"                          // a32 stosd
    "\x66\x58"                              // pop eax
    "\x66\x05\x80\x00\x00\x00"              // add eax, BUF / 16
    "\x66\x67\xab"                          // a32 stosd
    "\x66\x0f\xb7\x06\xd4\x02"              // movzx eax, word [psp]
    "\x66\xc1\xe0\x04"                      // shl eax, 4
    "\x66\x29\xd8"                          // sub eax, ebx
    "\x66\x67\xab"                          // a32 stosd
    "\x8e\x06\xd6\x02"                      // mov es, [psel]
    "\x26\x8b\x1e\x2c\x00"                  // mov bx, [es:0x2c]
    "\x66\x31\xc0"                          // xor eax, eax
    "\x85\xdb"                              // test bx, bx
    "\x74\x13"                              // jz noenv
    "\xb8\x06\x00"                          // mov ax, 6
    "\xcd\x31"                              // int 0x31
    "\x66\xc1\xe1\x10"                      // shl ecx, 16
    "\x89\xd1"                              // mov cx, dx
    "\x66\x89\xc8"                          // mov eax, ecx
    "\x66\x2b\x06\xdc\x02"                  // sub eax, [base]
    "\x0f\xa0"                              // noenv: push fs
    "\x07"                                  // pop es
    "\x66\x67\xab"                          // a32 stosd
    "\xdb\xe3"                              // fninit
    "\x66\x8b\x1e\x18\x04"                  // mov ebx, [HDR + 24]
    "\x66\x0f\xb7\x0e\xda\x02"              // movzx ecx, word [code]
    "\x0f\xa0"                              // push fs
    "\x1f"                                  // pop ds
    "\x0f\xa0"                              // push fs
    "\x17"                                  // pop ss
    "\x66\xbc\xe0\xff\x0f\x00"              // mov esp, INFO
    "\x66\x6a\x00"                          // push dword 0
    "\x66\x51"                              // push ecx
    "\x66\x53"                              // push ebx
    "\x66\x31\xc0"                          // xor eax, eax
    "\x8e\xe0"                              // mov fs, ax
    "\x8e\xe8"                              // mov gs, ax
    "\x66\xcb"                              // o32 retf
    "\x51"                                  // desc: push cx
    "\x31\xc0"                              // xor ax, ax
    "\xb9\x01\x00"                          // mov cx, 1
    "\xcd\x31"                              // int 0x31
    "\x72\x22"                              // jc nosel
    "\x89\xc3"                              // mov bx, ax
    "\x8b\x16\xdc\x02"                      // mov dx, [base]
    "\x8b\x0e\xde\x02"                      // mov cx, [base + 2]
    "\xb8\x07\x00"                          // mov ax, 7
    "\xcd\x31"                              // int 0x31
    "\x59"                                  // pop cx
    "\x51"                                  // push cx
    "\xb8\x09\x00"                          // mov ax, 9
    "\xcd\x31"                              // int 0x31
    "\xb9\xff\xff"                          // mov cx, 0xffff
    "\x89\xca"                              // mov dx, cx
    "\xb8\x08\x00"                          // mov ax, 8
    "\xcd\x31"                              // int 0x31
    "\x59"                                  // pop cx
    "\xc3"                                  // ret
    "\xe9\xfa\xfd"                          // nosel: jmp nomem
    "\x06"                                  // dos: push es
    "\x66\x57"                              // push edi
    "\x1e"                                  // push ds
    "\x07"                                  // pop es
    "\xa3\x10\x03"                          // mov [regs + 28], ax
    "\xa1\xd8\x02"                          // mov ax, [rseg]
    "\xa3\x18\x03"                          // mov [regs + 36], ax
    "\x66\xc7\x06\x22\x03\x00\x00\x00\x00"  // mov dword [regs + 46], 0
    "\x66\xbf\xf4\x02\x00\x00"              // mov edi, regs
    "\xb8\x00\x03"                          // mov ax, 0x300
    "\xbb\x21\x00"                          // mov bx, 0x21
    "\x31\xc9"                              // xor cx, cx
    "\xcd\x31"                              // int 0x31
    "\x66\x5f"                              // pop edi
    "\x07"                                  // pop es
    "\xc3"                                  // ret
    "\x00\x00"                              // psp dw 0
    "\x00\x00"                              // psel dw 0
    "\x00\x00"                              // rseg dw 0
    "\x00\x00"                              // code dw 0
    "\x00\x00\x00\x00"                      // base dd 0
    "\x00\x00\x00\x00"                      // entry dd 0
    // epb: EXEC's parameters, the command line at tail
    "\x00\x00\xf2\x02\x00\x00\x00"
    "\x00\x00\x00\x00\x00\x00\x00"
    "\x00\x0d"  // tail db 0, 13
    // regs: DPMI's real mode call structure
    "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
    "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0"
    "CWSDPMI.EXE\0"                                        // cws
    "No DPMI host for 32-bit programs: load CWSDPMI\r\n$"  // mhost
    "Not enough memory\r\n$"                               // mmem
    "Cannot read the program\r\n$";                        // mfile

void dosStub(Vec<u8>& out) {
  for (u8 b : mzHeader)
    out.push(b);
  for (u32 k = 0; k < sizeof stub - 1; k++)
    out.push((u8)stub[k]);
  if (out.n > DOS_STUB)
    fatal("internal: DOS stub of %u bytes", out.n);
  while (out.n < DOS_STUB)
    out.push((u8)0);
}
