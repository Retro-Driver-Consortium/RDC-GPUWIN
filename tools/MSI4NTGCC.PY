# SPDX-License-Identifier: GPL-2.0-or-later
# MSI4NTGCC.PY - make a GCC (mingw-w64) build of rdc-lib-msi4nt's msi4nt.h.
#
# usage: MSI4NTGCC.PY <upstream msi4nt.h> <output msi4nt.h>
#
# msi4nt.h is written for Visual C++ and the DDKs: on x86 it uses MSVC's
# __asm blocks. GPUWIN builds its NT drivers with mingw-w64 GCC, so this
# script adds a GCC branch beside each __asm block and leaves the MSVC code as
# it is. The output stays under msi4nt's own licence (MPL-2.0); every change
# is marked "GPUWIN GCC port". The script fails if the upstream text it
# expects has moved, so a new msi4nt release is checked, not guessed.

import sys

EDITS = []


def edit(old, new, count=1):
    EDITS.append((old, new, count))


# MMIO accessors: GCC takes the volatile C accessors of the non-MSVC branch.

# Compare-exchange and exchange with no import (cmpxchg needs a 486, as GPUWIN).
edit("""#if defined(MSI4NT_X86) && defined(_MSC_VER)
static LONG MsgIrqpCas(volatile LONG *Target, LONG New, LONG Old)
{""", """#if defined(MSI4NT_X86) && defined(__GNUC__) && !defined(_MSC_VER)
/* GPUWIN GCC port */
static LONG MsgIrqpCas(volatile LONG *Target, LONG New, LONG Old)
{
    LONG r;

    __asm__ __volatile__("lock; cmpxchgl %2, %1" : "=a"(r), "+m"(*Target) : "r"(New), "0"(Old) : "memory");
    return r;
}
#elif defined(MSI4NT_X86) && defined(_MSC_VER)
static LONG MsgIrqpCas(volatile LONG *Target, LONG New, LONG Old)
{""")
edit("""#if defined(MSI4NT_X86) && defined(_MSC_VER)
static LONG MsgIrqpXchg(volatile LONG *Target, LONG New)
{""", """#if defined(MSI4NT_X86) && defined(__GNUC__) && !defined(_MSC_VER)
/* GPUWIN GCC port */
static LONG MsgIrqpXchg(volatile LONG *Target, LONG New)
{
    __asm__ __volatile__("xchgl %0, %1" : "+r"(New), "+m"(*Target) : : "memory");
    return New;
}
#elif defined(MSI4NT_X86) && defined(_MSC_VER)
static LONG MsgIrqpXchg(volatile LONG *Target, LONG New)
{""")

edit("""static VOID MsgIrqpCli(VOID)
{
    __asm cli
}

static VOID MsgIrqpSti(VOID)
{
    __asm sti
}""", """static VOID MsgIrqpCli(VOID)
{
#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("cli" : : : "memory");   /* GPUWIN GCC port */
#else
    __asm cli
#endif
}

static VOID MsgIrqpSti(VOID)
{
#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("sti" : : : "memory");   /* GPUWIN GCC port */
#else
    __asm sti
#endif
}""")

edit("""static ULONG MsgIrqpPortIo(ULONG Address, ULONG Port, ULONG Width, BOOLEAN Read, ULONG Value)
{
    ULONG v = Value;

    __asm {""", """static ULONG MsgIrqpPortIo(ULONG Address, ULONG Port, ULONG Width, BOOLEAN Read, ULONG Value)
{
    ULONG v = Value;

#if defined(__GNUC__) && !defined(_MSC_VER)
    /* GPUWIN GCC port: the same accesses, in the same order */
    __asm__ __volatile__("outl %0, %w1" : : "a"(Address), "Nd"((USHORT)0xCF8));
    if (Read) {
        if (Width == 4) {
            __asm__ __volatile__("inl %w1, %0" : "=a"(v) : "Nd"((USHORT)Port));
        } else if (Width == 2) {
            USHORT w;

            __asm__ __volatile__("inw %w1, %0" : "=a"(w) : "Nd"((USHORT)Port));
            v = w;
        } else {
            UCHAR b;

            __asm__ __volatile__("inb %w1, %0" : "=a"(b) : "Nd"((USHORT)Port));
            v = b;
        }
    } else if (Width == 4) {
        __asm__ __volatile__("outl %0, %w1" : : "a"(v), "Nd"((USHORT)Port));
    } else if (Width == 2) {
        __asm__ __volatile__("outw %w0, %w1" : : "a"(v), "Nd"((USHORT)Port));
    } else {
        __asm__ __volatile__("outb %b0, %w1" : : "a"(v), "Nd"((USHORT)Port));
    }
    return v;
#else
    __asm {""")
edit("""    w1:
        out dx, al
    done:
    }
    return v;
}""", """    w1:
        out dx, al
    done:
    }
    return v;
#endif
}""")

edit("""static BOOLEAN MsgIrqpHaveCpuid(VOID)
{
    ULONG before;
    ULONG after;

    __asm {""", """static BOOLEAN MsgIrqpHaveCpuid(VOID)
{
    ULONG before;
    ULONG after;

#if defined(__GNUC__) && !defined(_MSC_VER)
    /* GPUWIN GCC port */
    __asm__ __volatile__("pushfl\\n\\tpopl %0\\n\\tmovl %0, %1\\n\\txorl $0x00200000, %0\\n\\t"
                         "pushl %0\\n\\tpopfl\\n\\tpushfl\\n\\tpopl %0\\n\\tpushl %1\\n\\tpopfl"
                         : "=&r"(after), "=&r"(before) : : "cc");
#else
    __asm {""")
edit("""        mov before, ecx
        mov after, eax
    }
    return ((before ^ after) & 0x00200000UL) ? TRUE : FALSE;""", """        mov before, ecx
        mov after, eax
    }
#endif
    return ((before ^ after) & 0x00200000UL) ? TRUE : FALSE;""")

edit("""    __asm {
        push ebx
        mov eax, Leaf
        xor ecx, ecx
        _emit 0x0F
        _emit 0xA2
        mov a, eax
        mov d, edx
        pop ebx
    }""", """#if defined(__GNUC__) && !defined(_MSC_VER)
    {
        ULONG b, c;     /* GPUWIN GCC port */

        __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(Leaf), "c"(0));
    }
#else
    __asm {
        push ebx
        mov eax, Leaf
        xor ecx, ecx
        _emit 0x0F
        _emit 0xA2
        mov a, eax
        mov d, edx
        pop ebx
    }
#endif""")

edit("""    __asm {
        mov ecx, 0x1B
        _emit 0x0F
        _emit 0x32
        mov lo, eax
        mov hi, edx
    }""", """#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x1B));   /* GPUWIN GCC port */
#else
    __asm {
        mov ecx, 0x1B
        _emit 0x0F
        _emit 0x32
        mov lo, eax
        mov hi, edx
    }
#endif""")

edit("""    __asm { sidt idtr }""", """#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("sidt %0" : "=m"(idtr));     /* GPUWIN GCC port */
#else
    __asm { sidt idtr }
#endif""", count=2)

edit("""    __asm {
        pushfd
        pop flags
        cli
    }""", """#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("pushfl\\n\\tpopl %0\\n\\tcli" : "=r"(flags) : : "memory");   /* GPUWIN GCC port */
#else
    __asm {
        pushfd
        pop flags
        cli
    }
#endif""")
edit("""    __asm {
        push flags
        popfd
    }""", """#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("pushl %0\\n\\tpopfl" : : "r"(flags) : "memory", "cc");   /* GPUWIN GCC port */
#else
    __asm {
        push flags
        popfd
    }
#endif""")

edit("""        __asm {
            mov dx, MSI4NT_TEST_PIC_NOTE_PORT
            mov al, 52h
            out dx, al
        }""", """#if defined(__GNUC__) && !defined(_MSC_VER)
        __asm__ __volatile__("outb %b0, %w1" : : "a"(0x52), "Nd"((USHORT)MSI4NT_TEST_PIC_NOTE_PORT));
#else
        __asm {
            mov dx, MSI4NT_TEST_PIC_NOTE_PORT
            mov al, 52h
            out dx, al
        }
#endif""")

edit("""    __asm mov selector, cs""", """#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("movw %%cs, %0" : "=r"(selector));   /* GPUWIN GCC port */
#else
    __asm mov selector, cs
#endif""")

edit("""    UCHAR v;

    __asm {
        mov dx, Port
        in al, dx
        mov v, al
    }
    return v;""", """    UCHAR v;

#if defined(__GNUC__) && !defined(_MSC_VER)
    __asm__ __volatile__("inb %w1, %0" : "=a"(v) : "Nd"(Port));   /* GPUWIN GCC port */
#else
    __asm {
        mov dx, Port
        in al, dx
        mov v, al
    }
#endif
    return v;""")

# amd64: GCC has __inbyte as an inline of its own (no #pragma intrinsic).
edit("""#if defined(MSI4NT_AMD64)
unsigned char __inbyte(unsigned short Port);
#pragma intrinsic(__inbyte)
#endif""", """#if defined(MSI4NT_AMD64) && !(defined(__GNUC__) && !defined(_MSC_VER))
unsigned char __inbyte(unsigned short Port);
#pragma intrinsic(__inbyte)
#endif""")


def main():
    src, dst = sys.argv[1], sys.argv[2]
    s = open(src, newline="").read()
    crlf = "\r\n" in s
    s = s.replace("\r\n", "\n")
    for old, new, count in EDITS:
        n = s.count(old)
        if n != count:
            sys.exit("MSI4NTGCC: expected %d of:\n%s\nfound %d" % (count, old[:200], n))
        s = s.replace(old, new)
    head = ("/* GPUWIN GCC port of msi4nt.h, generated by tools/MSI4NTGCC.PY from\n"
            " * https://github.com/Retro-Driver-Consortium/rdc-lib-msi4nt (MPL-2.0).\n"
            " * Only GCC branches beside the MSVC __asm blocks were added. */\n")
    s = head + s
    if crlf:
        s = s.replace("\n", "\r\n")
    open(dst, "w", newline="").write(s)


if __name__ == "__main__":
    main()
