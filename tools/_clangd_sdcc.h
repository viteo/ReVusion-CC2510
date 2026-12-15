/* ============================================================================
 * CLANGD / LSP PARSER ARTIFACT ONLY — NOT USED BY SDCC OR THE FIRMWARE BUILD
 * ============================================================================
 * This file is force-included exclusively by clangd (via compile_commands.json)
 * so that Clang's C11 parser can index SDCC/8051 sources for IDE navigation,
 * find-references, and rename refactoring.
 */
#ifndef _CLANGD_SDCC_H
#define _CLANGD_SDCC_H

/* Satisfy SDCC's <mcs51/compiler.h> #ifdef guards while parsing under clangd */
#ifndef SDCC
#define SDCC 460
#endif
#ifndef __SDCC
#define __SDCC 4_6_0
#endif

/* Strip SDCC-only storage-class / address-space / ISR qualifiers for clangd */
#define __xdata
#define __code
#define __data
#define __idata
#define __pdata
#define __reentrant
#define __naked
#define __at(x)
#define __interrupt(x)
#define __using(x)

/* Stub SDCC SFR keywords used inside <cc2510fx.h> / <mcs51/compiler.h> */
typedef volatile unsigned char __sfr;
typedef volatile unsigned char __sbit;
typedef volatile unsigned short __sfr16;
typedef volatile unsigned long __sfr32;

/* Stub SDCC inline-assembly blocks so clangd does not choke on 8051 mnemonics */
#define __asm
#define __endasm
#define ljmp(addr) (void)(addr)
#define __asm__(x) ((void)0)

/* Pre-include <mcs51/compiler.h> so clangd uses this no-op NOP() override
 * instead of `__asm NOP __endasm` (the COMPILER_H guard skips re-inclusion). */
#include <compiler.h>
#undef NOP
#define NOP() ((void)0)

#endif
