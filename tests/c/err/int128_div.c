// error: the division of __int128 is not supported yet
// not-on: rv32 ppc i386 arm mips mipsel sparc m68k m68k-amigaos hppa sh4 i860 avr bfin i386-windows i386-dos ppc-macos
__int128 f(__int128 a) { return a / 3; }
