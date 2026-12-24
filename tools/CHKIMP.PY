#!/usr/bin/env python3
"""CHKIMP.PY <gpuwin.sys> | <gpuwin4.dll> nt4 (from WINVBE's chkimp.py; SPDX-License-Identifier:
GPL-2.0-only): the i386 miniport must load on Windows NT 3.1 - every import
has to exist in NT 3.1's VIDEOPRT.SYS / NTOSKRNL.EXE. Functions of later
versions are looked up at run time instead
(VIDEO_PORT_CONFIG_INFO.VideoPortGetProcAddress, Windows 2000 and later)."""
import struct, sys

NT31_VIDEOPRT = set(['VideoPortCompareMemory', 'VideoPortDisableInterrupt', 'VideoPortEnableInterrupt', 'VideoPortFreeDeviceBase', 'VideoPortGetDeviceBase', 'VideoPortGetDeviceData', 'VideoPortGetRegistryParameters', 'VideoPortInitialize', 'VideoPortInt10', 'VideoPortLogError', 'VideoPortMapMemory', 'VideoPortMoveMemory', 'VideoPortReadPortBufferUchar', 'VideoPortReadPortBufferUlong', 'VideoPortReadPortBufferUshort', 'VideoPortReadPortUchar', 'VideoPortReadPortUlong', 'VideoPortReadPortUshort', 'VideoPortReadRegisterBufferUchar', 'VideoPortReadRegisterBufferUlong', 'VideoPortReadRegisterBufferUshort', 'VideoPortReadRegisterUchar', 'VideoPortReadRegisterUlong', 'VideoPortReadRegisterUshort', 'VideoPortScanRom', 'VideoPortSetRegistryParameters', 'VideoPortSetTrappedEmulatorPorts', 'VideoPortStallExecution', 'VideoPortSynchronizeExecution', 'VideoPortUnmapMemory', 'VideoPortVerifyAccessRanges', 'VideoPortWritePortBufferUchar', 'VideoPortWritePortBufferUlong', 'VideoPortWritePortBufferUshort', 'VideoPortWritePortUchar', 'VideoPortWritePortUlong', 'VideoPortWritePortUshort', 'VideoPortWriteRegisterBufferUchar', 'VideoPortWriteRegisterBufferUlong', 'VideoPortWriteRegisterBufferUshort', 'VideoPortWriteRegisterUchar', 'VideoPortWriteRegisterUlong', 'VideoPortWriteRegisterUshort', 'VideoPortZeroMemory'])
# NTOSKRNL.EXE imports checked against NT 3.1 (add new ones only after checking)
NT31_NTOSKRNL = {"IoGetCurrentProcess", "MmIsAddressValid", "ZwOpenKey", "ZwSetValueKey", "ZwClose",
                 "ExAllocatePool", "ExFreePool", "MmMapIoSpace", "MmUnmapIoSpace"}  # checked against NT 3.1 NTOSKRNL.EXE
# used by GPUWIN, documented in the NT 3.1 DDK but not yet checked against
# the NT 3.1 SP0 NTOSKRNL.EXE export table (docs/STATUS.MD lists the check)
NT31_NTOSKRNL |= {"MmGetPhysicalAddress", "MmAllocateContiguousMemory", "MmFreeContiguousMemory", "DbgPrint"}
# the service and msi4nt's classic image (GWNTSVC.C, GWMSI.C), checked against the export
# table of NT 3.1 SP0's NTOSKRNL.EXE (and NT 3.51's and NT 4.0 SP1's) on 2026-12-19
NT31_NTOSKRNL |= {"PsCreateSystemThread", "PsTerminateSystemThread", "KeInitializeMutex", "KeReleaseMutex",
                  "KeWaitForSingleObject", "KeInitializeEvent", "KeSetEvent", "KeInitializeDpc",
                  "KeInsertQueueDpc", "KeSetPriorityThread", "KeGetCurrentThread", "KeQueryTimeIncrement",
                  "KeQuerySystemTime", "NtSetInformationThread", "PsThreadType", "KeNumberProcessors",
                  "ObReferenceObjectByPointer", "ObDereferenceObject", "ZwCreateKey", "KeSynchronizeExecution",
                  "IoConnectInterrupt", "IoDisconnectInterrupt"}
# the firmware package (GWOSNT.C: ZwCreateFile, ZwReadFile), checked against the
# export table of NT 3.1 SP0's NTOSKRNL.EXE on 2026-12-20
NT31_NTOSKRNL |= {"ZwCreateFile", "ZwReadFile", "ZwWriteFile"}  # GPUWIN.LOG: ZwWriteFile
# GWDRM's control device (GWDRMNT.C), checked against NT 3.1 SP0's NTOSKRNL.EXE
# export table on 2026-12-21 (IofCompleteRequest is 3.5 and later)
NT31_NTOSKRNL |= {"IoCreateDevice", "IoCreateSymbolicLink", "IoCompleteRequest", "IoAllocateMdl", "IoFreeMdl",
                  "MmMapLockedPages", "MmUnmapLockedPages"}
# waits that let others in (GWNTSVC.C), checked against the same table on 2026-12-23
NT31_NTOSKRNL |= {"KeInitializeSemaphore", "KeReleaseSemaphore"}
# HAL.DLL: checked against NT 3.1 SP0's HAL.DLL the same day
NT31_HAL = {"KeRaiseIrql", "KeLowerIrql", "KeGetCurrentIrql", "HalGetInterruptVector", "KeStallExecutionProcessor"}

# GPUWIN's display driver for NT 4.0: checked against the export table of NT 4.0
# SP1's WIN32K.SYS on 2026-12-22 (add new ones only after checking)
NT4_WIN32K = {"CLIPOBJ_bEnum", "CLIPOBJ_cEnumStart", "EngAllocMem", "EngAssociateSurface", "EngBitBlt",
              "EngCopyBits", "EngCreateBitmap", "EngCreateDeviceSurface", "EngCreatePalette",
              "EngDeletePalette", "EngDeleteSurface", "EngDeviceIoControl", "EngFillPath",
              "EngFreeMem", "EngLineTo", "EngLockSurface", "EngPaint", "EngStretchBlt",
              "EngStrokeAndFillPath", "EngStrokePath", "EngTextOut", "EngUnlockSurface",
              "PALOBJ_cGetColors", "PATHOBJ_vGetBounds", "STROBJ_bEnum", "STROBJ_vEnumStart"}

def main(p, sysname='Windows NT 3.1'):
    d = open(p, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    opt = pe + 24
    dd = opt + 96
    nsec = struct.unpack_from('<H', d, pe + 6)[0]
    sopt = struct.unpack_from('<H', d, pe + 20)[0]
    secs = []
    for i in range(nsec):
        o = pe + 24 + sopt + i * 40
        vs, va, rs, ra = struct.unpack_from('<IIII', d, o + 8)
        secs.append((va, max(vs, rs), ra))
    def r(rva):
        for va, sz, ra in secs:
            if va <= rva < va + sz:
                return rva - va + ra
        raise ValueError(hex(rva))
    def cstr(o):
        return d[o:d.index(b'\0', o)].decode()
    io = r(struct.unpack_from('<I', d, dd + 8)[0])
    bad = []
    while True:
        oft, ts, fc, name, ft = struct.unpack_from('<IIIII', d, io)
        if not name:
            break
        dll = cstr(r(name)).lower()
        allow = NT31_VIDEOPRT if dll == 'videoprt.sys' else NT31_NTOSKRNL if dll == 'ntoskrnl.exe' else \
            NT31_HAL if dll == 'hal.dll' else NT4_WIN32K if dll == 'win32k.sys' else set()
        t = r(oft or ft)
        while True:
            v = struct.unpack_from('<I', d, t)[0]
            if not v:
                break
            fn = '#%d' % (v & 0xffff) if v & 0x80000000 else cstr(r(v) + 2)
            if fn not in allow:
                bad.append(dll + '!' + fn)
            t += 4
        io += 20
    if bad:
        print('%s: imports missing on %s: %s' % (p, sysname, ', '.join(bad)))
        sys.exit(1)

main(sys.argv[1], *(['Windows NT 4.0'] if len(sys.argv) > 2 and sys.argv[2] == 'nt4' else []))
