#include <jni.h>
#include "n64/mips_cpu.h"
#include "n64/cp0.h"
#include "n64/rdram.h"
#include "n64/tlb.h"
#include "n64/bus.h"
#include "n64/machine.h"
#include "n64/framebuffer.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <sstream>
#include <iomanip>
#include <string>
#include <vector>
#include <android/log.h>
extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeRdramSelfTest(JNIEnv*, jclass) {
    m64plus::n64::Rdram memory;
    if (memory.size() != m64plus::n64::Rdram::kSize) return JNI_FALSE;
    constexpr std::uint32_t address = 0x100;
    constexpr std::uint32_t expected = 0x80371240;
    std::uint32_t actual = 0;
    if (!memory.write32(address, expected) || !memory.read32(address, actual)) return JNI_FALSE;
    if (actual != expected) return JNI_FALSE;
    std::uint8_t first = 0;
    if (!memory.read8(address, first) || first != 0x80) return JNI_FALSE;
    if (memory.write32(static_cast<std::uint32_t>(memory.size() - 2U), expected)) return JNI_FALSE;
    return JNI_TRUE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu; using m64plus::n64::Rdram;
    Rdram memory;
    constexpr std::uint32_t program[] = {0x3C081234U,0x35085678U,0x2409FFFFU,0x0109502DU,0x654B0010U,0x000B6040U};
    for (std::uint32_t i=0;i<6;++i) if(!memory.write32(i*4U,program[i])) return JNI_FALSE;
    MipsCpu cpu;
    for(unsigned i=0;i<6;++i) if(!cpu.step(memory)) return JNI_FALSE;
    if(cpu.reg(8)!=0x12345678ULL || cpu.reg(9)!=0xFFFFFFFFFFFFFFFFULL ||
       cpu.reg(10)!=0x12345677ULL || cpu.reg(11)!=0x12345687ULL ||
       cpu.reg(12)!=0x2468AD0EULL || cpu.reg(0)!=0 || cpu.pc()!=24 ||
       cpu.instructionsExecuted()!=6) return JNI_FALSE;
    return JNI_TRUE;
}
extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuBranchSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu; using m64plus::n64::Rdram;
    Rdram memory;
    // BEQ taken: execute the delay slot, skip address 8, continue at 12.
    const std::uint32_t branchProgram[] = {0x24080001U,0x11080002U,0x24090007U,0x24090009U,0x240A000BU};
    for(std::uint32_t i=0;i<5;++i) if(!memory.write32(i*4U,branchProgram[i])) return JNI_FALSE;
    MipsCpu branchCpu;
    for(unsigned i=0;i<4;++i) if(!branchCpu.step(memory)) return JNI_FALSE;
    if(branchCpu.pc()!=12 || branchCpu.reg(9)!=7 || branchCpu.reg(10)!=0) return JNI_FALSE;
    if(!branchCpu.step(memory) || branchCpu.reg(10)!=11) return JNI_FALSE;
    // JAL to 16, execute delay slot, JR ra back to 8, execute JR delay slot.
    Rdram jumpMemory;
    const std::uint32_t jumpProgram[] = {0x0C000004U,0x24080001U,0x24080002U,0x00000000U,
                                         0x03E00008U,0x24090003U};
    for(std::uint32_t i=0;i<6;++i) if(!jumpMemory.write32(i*4U,jumpProgram[i])) return JNI_FALSE;
    MipsCpu jumpCpu;
    for(unsigned i=0;i<4;++i) if(!jumpCpu.step(jumpMemory)) return JNI_FALSE;
    if(jumpCpu.pc()!=8 || jumpCpu.reg(31)!=8 || jumpCpu.reg(8)!=1 || jumpCpu.reg(9)!=3) return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuMemorySelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu; using m64plus::n64::Rdram;
    Rdram memory;
    // t0=0x100; t1=0x81234567; SW; signed/unsigned byte and word loads.
    const std::uint32_t program[] = {
        0x24080100U, 0x3C098123U, 0x35294567U, 0xAD090000U,
        0x810A0000U, 0x910B0000U, 0x8D0C0000U, 0x9D0D0000U,
        0x240E1234U, 0xA50E0004U, 0x950F0004U,
        0xAC090008U, 0x8C100008U
    };
    for (std::uint32_t i=0;i<sizeof(program)/sizeof(program[0]);++i)
        if(!memory.write32(i*4U,program[i])) return JNI_FALSE;
    MipsCpu cpu;
    for(unsigned i=0;i<sizeof(program)/sizeof(program[0]);++i)
        if(!cpu.step(memory)) return JNI_FALSE;
    if(cpu.reg(10)!=0xFFFFFFFFFFFFFF81ULL) return JNI_FALSE;
    if(cpu.reg(11)!=0x81ULL) return JNI_FALSE;
    if(cpu.reg(12)!=0xFFFFFFFF81234567ULL) return JNI_FALSE;
    if(cpu.reg(13)!=0x81234567ULL) return JNI_FALSE;
    if(cpu.reg(15)!=0x1234ULL) return JNI_FALSE;
    if(cpu.reg(16)!=0xFFFFFFFF81234567ULL) return JNI_FALSE;
    // Misaligned word access must fail safely.
    Rdram badMemory;
    if(!badMemory.write32(0,0x8D080001U)) return JNI_FALSE; // LW t0,1(zero)
    MipsCpu badCpu;
    if(!badCpu.step(badMemory)) return JNI_FALSE;
    if(badCpu.pc()!=0xFFFFFFFF80000180ULL) return JNI_FALSE;
    if(((badCpu.cp0().read(m64plus::n64::Cp0::kCause)>>2U)&0x1FULL)!=4U) return JNI_FALSE;
    if(badCpu.cp0().read(m64plus::n64::Cp0::kBadVAddr)!=1U) return JNI_FALSE;

    // Exercise 64-bit LD/SD and byte/halfword stores with big-endian data.
    Rdram wideMemory;
    constexpr std::uint64_t wideValue = 0x1122334455667788ULL;
    if(!wideMemory.write64(0x200, wideValue)) return JNI_FALSE;
    const std::uint32_t wideProgram[] = {
        0x24080200U, // ADDIU t0,zero,0x200
        0xDD090000U, // LD t1,0(t0)
        0xFD090008U, // SD t1,8(t0)
        0xDD0A0008U, // LD t2,8(t0)
        0x3C0BAABBU, // LUI t3,0xAABB
        0x356BCCDDU, // ORI t3,t3,0xCCDD
        0xA10B0010U, // SB t3,16(t0)
        0xA50B0012U, // SH t3,18(t0)
        0x910C0010U, // LBU t4,16(t0)
        0x950D0012U  // LHU t5,18(t0)
    };
    for(std::uint32_t i=0;i<sizeof(wideProgram)/sizeof(wideProgram[0]);++i)
        if(!wideMemory.write32(i*4U,wideProgram[i])) return JNI_FALSE;
    MipsCpu wideCpu;
    for(unsigned i=0;i<sizeof(wideProgram)/sizeof(wideProgram[0]);++i)
        if(!wideCpu.step(wideMemory)) return JNI_FALSE;
    if(wideCpu.reg(9)!=wideValue || wideCpu.reg(10)!=wideValue) return JNI_FALSE;
    if(wideCpu.reg(12)!=0xDDULL || wideCpu.reg(13)!=0xCCDDULL) return JNI_FALSE;
    std::uint64_t copiedValue = 0;
    if(!wideMemory.read64(0x208,copiedValue) || copiedValue!=wideValue) return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCp0SelfTest(JNIEnv*, jclass) {
    using m64plus::n64::Cp0;
    using m64plus::n64::ExceptionCode;
    Cp0 cp0;
    if (cp0.read(Cp0::kStatus) != 0 || cp0.exceptionLevel()) return JNI_FALSE;
    // Address error in a branch delay slot: EPC points to the branch.
    const std::uint64_t vector = cp0.raiseException(ExceptionCode::AddressLoad,
                                                     0xFFFFFFFF80001004ULL, true,
                                                     0xFFFFFFFFA0000001ULL);
    if (vector != 0xFFFFFFFF80000180ULL) return JNI_FALSE;
    if (cp0.read(Cp0::kEpc) != 0xFFFFFFFF80001000ULL) return JNI_FALSE;
    if (cp0.read(Cp0::kBadVAddr) != 0xFFFFFFFFA0000001ULL) return JNI_FALSE;
    if ((cp0.read(Cp0::kCause) & (1ULL << 31U)) == 0) return JNI_FALSE;
    if (((cp0.read(Cp0::kCause) >> 2U) & 0x1FULL) != 4U) return JNI_FALSE;
    if (!cp0.exceptionLevel()) return JNI_FALSE;
    // Nested exception must preserve the original EPC.
    cp0.raiseException(ExceptionCode::Breakpoint, 0xFFFFFFFF80002000ULL);
    if (cp0.read(Cp0::kEpc) != 0xFFFFFFFF80001000ULL) return JNI_FALSE;
    if (cp0.exceptionReturn() != 0xFFFFFFFF80001000ULL || cp0.exceptionLevel()) return JNI_FALSE;
    // Count/Compare timer interrupt; writing Compare acknowledges it.
    if (!cp0.write(Cp0::kCount, 4) || !cp0.write(Cp0::kCompare, 6)) return JNI_FALSE;
    cp0.tick();
    cp0.tick();
    if ((cp0.read(Cp0::kCause) & (1ULL << 15U)) == 0) return JNI_FALSE;
    if (!cp0.write(Cp0::kCompare, 10)) return JNI_FALSE;
    if ((cp0.read(Cp0::kCause) & (1ULL << 15U)) != 0) return JNI_FALSE;
    // BEV selects the boot exception vector.
    if (!cp0.write(Cp0::kStatus, Cp0::kStatusBev)) return JNI_FALSE;
    if (cp0.raiseException(ExceptionCode::Syscall, 0xFFFFFFFF80003000ULL) !=
        0xFFFFFFFFBFC00380ULL) return JNI_FALSE;
    cp0.exceptionReturn();
    if (cp0.raiseException(ExceptionCode::TlbLoad, 0x00401234ULL, false,
                           0x00401234ULL, true) != 0xFFFFFFFFBFC00200ULL)
        return JNI_FALSE;
    // TLB-related CP0 register masks and read-only Random behavior.
    if (!cp0.write(Cp0::kIndex, 0xFFFFFFFFULL) || cp0.read(Cp0::kIndex) != 0x8000001FULL)
        return JNI_FALSE;
    if (!cp0.write(Cp0::kEntryLo0, 0xFFFFFFFFULL) ||
        cp0.read(Cp0::kEntryLo0) != 0x03FFFFFFULL) return JNI_FALSE;
    if (!cp0.write(Cp0::kEntryHi, 0xFFFFFFFFULL) ||
        cp0.read(Cp0::kEntryHi) != 0xFFFFE0FFULL) return JNI_FALSE;
    if (!cp0.write(Cp0::kWired, 4) || cp0.read(Cp0::kWired) != 4 ||
        cp0.read(Cp0::kRandom) != 31) return JNI_FALSE;
    if (cp0.write(Cp0::kRandom, 2)) return JNI_FALSE;
    if (!cp0.write(Cp0::kPageMask, 0x01FFE000ULL) || cp0.read(Cp0::kPageMask) != 0)
        return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuExceptionIntegrationSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu;
    using m64plus::n64::Rdram;
    using m64plus::n64::Cp0;
    Rdram memory;
    // Reserved opcode is delivered to the general exception vector.
    if (!memory.write32(0, 0xFC000000U)) return JNI_FALSE;
    MipsCpu cpu;
    if (!cpu.step(memory)) return JNI_FALSE;
    if (cpu.pc() != 0xFFFFFFFF80000180ULL || !cpu.cp0().exceptionLevel()) return JNI_FALSE;
    if (((cpu.cp0().read(Cp0::kCause) >> 2U) & 0x1FULL) != 10U) return JNI_FALSE;
    if (cpu.cp0().read(Cp0::kEpc) != 0U) return JNI_FALSE;

    // Misaligned fetch raises AdEL and records the bad virtual address.
    MipsCpu fetchCpu;
    fetchCpu.reset(2);
    if (!fetchCpu.step(memory)) return JNI_FALSE;
    if (fetchCpu.pc() != 0xFFFFFFFF80000180ULL) return JNI_FALSE;
    if (fetchCpu.cp0().read(Cp0::kBadVAddr) != 2U) return JNI_FALSE;

    // Fault in a branch delay slot records the branch PC and BD flag.
    Rdram delayMemory;
    const std::uint32_t delayProgram[] = {0x10000001U, 0xFC000000U};
    if (!delayMemory.write32(0, delayProgram[0]) || !delayMemory.write32(4, delayProgram[1]))
        return JNI_FALSE;
    MipsCpu delayCpu;
    if (!delayCpu.step(delayMemory) || !delayCpu.step(delayMemory)) return JNI_FALSE;
    if (delayCpu.cp0().read(Cp0::kEpc) != 0U) return JNI_FALSE;
    if ((delayCpu.cp0().read(Cp0::kCause) & (1ULL << 31U)) == 0) return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuCp0InstructionSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu;
    using m64plus::n64::Rdram;
    using m64plus::n64::Cp0;
    Rdram memory;
    // Set EPC=0x20, read Count, then set EXL and execute ERET.
    const std::uint32_t program[] = {
        0x24090020U, // ADDIU t1,zero,0x20
        0x40897000U, // MTC0 t1,EPC
        0x40084800U, // MFC0 t0,Count
        0x240A0002U, // ADDIU t2,zero,2 (EXL)
        0x408A6000U, // MTC0 t2,Status
        0x42000018U  // ERET
    };
    for (std::uint32_t i=0;i<sizeof(program)/sizeof(program[0]);++i)
        if (!memory.write32(i*4U, program[i])) return JNI_FALSE;
    MipsCpu cpu;
    for (unsigned i=0;i<6;++i) if (!cpu.step(memory)) return JNI_FALSE;
    if (cpu.reg(8) != 2U) return JNI_FALSE; // Count advanced once per completed instruction
    if (cpu.pc() != 0x20U || cpu.cp0().exceptionLevel()) return JNI_FALSE;
    if (cpu.cp0().read(Cp0::kEpc) != 0x20U) return JNI_FALSE;
    // ERET in a delay slot is architecturally reserved.
    Rdram delayMemory;
    if (!delayMemory.write32(0,0x10000001U) || !delayMemory.write32(4,0x42000018U))
        return JNI_FALSE;
    MipsCpu delayCpu;
    if (!delayCpu.step(delayMemory) || !delayCpu.step(delayMemory)) return JNI_FALSE;
    if (((delayCpu.cp0().read(Cp0::kCause)>>2U)&0x1FULL) != 10U) return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeTlbSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::Tlb;
    using m64plus::n64::TlbResult;
    Tlb tlb;
    if (tlb.size() != 32U) return JNI_FALSE;
    std::uint32_t physical = 0;
    // Unmapped kernel segments bypass the TLB.
    if (tlb.translate(0x80001234ULL, 0, false, physical) != TlbResult::Success ||
        physical != 0x00001234U) return JNI_FALSE;
    if (tlb.translate(0xA0005678ULL, 0, true, physical) != TlbResult::Success ||
        physical != 0x00005678U) return JNI_FALSE;
    // Two 4 KiB pages form one 8 KiB TLB pair.
    if (!tlb.writeEntry(3, 0x00400000U, 7, 0x00012U, 0x00034U,
                        true, true, true, false, false)) return JNI_FALSE;
    if (tlb.translate(0x00400123ULL, 7, false, physical) != TlbResult::Success ||
        physical != 0x00012123U) return JNI_FALSE;
    if (tlb.translate(0x00401123ULL, 7, false, physical) != TlbResult::Success ||
        physical != 0x00034123U) return JNI_FALSE;
    if (tlb.translate(0x00400123ULL, 8, false, physical) != TlbResult::Miss)
        return JNI_FALSE;
    if (tlb.translate(0x00401123ULL, 7, true, physical) != TlbResult::Modified)
        return JNI_FALSE;
    if (!tlb.writeEntry(4, 0x00600000U, 9, 0x00056U, 0x00078U,
                        true, false, true, false, false)) return JNI_FALSE;
    if (tlb.translate(0x00601000ULL, 9, false, physical) != TlbResult::Invalid)
        return JNI_FALSE;
    // Global entries ignore ASID.
    if (!tlb.writeEntry(5, 0x00800000U, 1, 0x0009AU, 0x0009BU,
                        true, true, true, true, true)) return JNI_FALSE;
    if (tlb.translate(0x00800200ULL, 99, false, physical) != TlbResult::Success ||
        physical != 0x0009A200U) return JNI_FALSE;
    // TLBP matches VPN2 and ASID/global, independent of V/D bits.
    if (tlb.probe(0x00401123ULL, 7) != 3 ||
        tlb.probe(0x00400123ULL, 8) != -1 ||
        tlb.probe(0x00800200ULL, 99) != 5) return JNI_FALSE;
    // TLBR-style readback returns the exact EntryLo state.
    m64plus::n64::TlbEntryData entry{};
    if (!tlb.readEntry(3, entry) || entry.virtualPairBase != 0x00400000U ||
        entry.asid != 7 || entry.evenPfn != 0x12U || entry.oddPfn != 0x34U ||
        !entry.evenValid || !entry.oddValid || !entry.evenDirty || entry.oddDirty ||
        entry.global) return JNI_FALSE;
    if (tlb.readEntry(31, entry)) return JNI_FALSE;
    tlb.reset();
    if (tlb.translate(0x00400123ULL, 7, false, physical) != TlbResult::Miss)
        return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuTlbInstructionSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu; using m64plus::n64::Rdram; using m64plus::n64::Cp0;
    Rdram memory;
    const std::uint32_t program[] = {
        0x3C090040U, 0x35290007U, 0x40895000U,
        0x240A0487U, 0x408A1000U, 0x240B0D03U, 0x408B1800U,
        0x240C0003U, 0x408C0000U, 0x42000002U,
        0x3C0D0060U, 0x35AD0009U, 0x408D5000U, 0x42000008U,
        0x3C0D0040U, 0x35AD0007U, 0x408D5000U, 0x42000008U,
        0x42000001U, 0x400E5000U, 0x400F1000U
    };
    for (std::uint32_t i=0;i<sizeof(program)/sizeof(program[0]);++i)
        if (!memory.write32(i*4U, program[i])) return JNI_FALSE;
    MipsCpu cpu;
    for (unsigned i=0;i<sizeof(program)/sizeof(program[0]);++i)
        if (!cpu.step(memory)) return JNI_FALSE;
    if (cpu.reg(14) != 0x00400007ULL || cpu.reg(15) != 0x00000487ULL ||
        cpu.cp0().read(Cp0::kIndex) != 3ULL) return JNI_FALSE;

    Rdram randomMemory;
    const std::uint32_t randomProgram[] = {
        0x2408001FU, 0x40883000U, 0x24090002U,
        0x3C0A0080U, 0x354A0002U, 0x408A5000U,
        0x240B0003U, 0x408B1000U, 0x408B1800U,
        0x42000006U, 0x42000008U, 0x400C0000U
    };
    for (std::uint32_t i=0;i<sizeof(randomProgram)/sizeof(randomProgram[0]);++i)
        if (!randomMemory.write32(i*4U, randomProgram[i])) return JNI_FALSE;
    MipsCpu randomCpu;
    for (unsigned i=0;i<sizeof(randomProgram)/sizeof(randomProgram[0]);++i)
        if (!randomCpu.step(randomMemory)) return JNI_FALSE;
    if (randomCpu.reg(12) != 31ULL || randomCpu.cp0().read(Cp0::kIndex) != 31ULL)
        return JNI_FALSE;
    return JNI_TRUE;
}


extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuTlbTranslationSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu;
    using m64plus::n64::Rdram;
    using m64plus::n64::Cp0;
    Rdram memory;

    // Bootstrap through physical RDRAM, install an 8 KiB TLB pair, then
    // jump into the mapped virtual page before enabling address translation.
    const std::uint32_t bootstrap[] = {
        0x3C080040U, // LUI t0,0x0040 -> EntryHi VPN2 0x00400000, ASID 0
        0x40885000U, // MTC0 t0,EntryHi
        0x24090087U, // ADDIU t1,zero, PFN=2, G/V/D = 1
        0x40891000U, // MTC0 t1,EntryLo0
        0x240900C7U, // ADDIU t1,zero, PFN=3, G/V/D = 1
        0x40891800U, // MTC0 t1,EntryLo1
        0x240A0000U, // ADDIU t2,zero,0
        0x40820000U, // MTC0 t2,Index
        0x42000002U, // TLBWI
        0x08100010U, // J 0x00400040
        0x00000000U  // delay slot
    };
    for (std::uint32_t i = 0; i < sizeof(bootstrap) / sizeof(bootstrap[0]); ++i)
        if (!memory.write32(i * 4U, bootstrap[i])) return JNI_FALSE;

    const std::uint32_t virtualProgram[] = {
        0x24081234U, // ADDIU t0,zero,0x1234
        0x3C090040U, // LUI t1,0x0040
        0x35290080U, // ORI t1,t1,0x0080
        0xAD280000U, // SW t0,0(t1) through TLB
        0x8D2A0000U  // LW t2,0(t1) through TLB
    };
    for (std::uint32_t i = 0; i < sizeof(virtualProgram) / sizeof(virtualProgram[0]); ++i)
        if (!memory.write32(0x2040U + i * 4U, virtualProgram[i])) return JNI_FALSE;

    MipsCpu cpu;
    for (unsigned i = 0; i < sizeof(bootstrap) / sizeof(bootstrap[0]); ++i)
        if (!cpu.step(memory)) return JNI_FALSE;
    if (cpu.pc() != 0x00400040ULL) return JNI_FALSE;
    cpu.setTlbEnabled(true);
    for (unsigned i = 0; i < sizeof(virtualProgram) / sizeof(virtualProgram[0]); ++i)
        if (!cpu.step(memory)) return JNI_FALSE;

    std::uint32_t stored = 0;
    if (!memory.read32(0x2080U, stored) || stored != 0x1234U) return JNI_FALSE;
    if (cpu.reg(10) != 0x1234ULL || cpu.pc() != 0x00400054ULL) return JNI_FALSE;

    // An unmapped virtual instruction fetch must enter the TLB-load vector.
    MipsCpu missCpu;
    missCpu.reset(0x00500000ULL);
    missCpu.setTlbEnabled(true);
    if (!missCpu.step(memory)) return JNI_FALSE;
    if (missCpu.pc() != 0xFFFFFFFF80000000ULL) return JNI_FALSE;
    if (((missCpu.cp0().read(Cp0::kCause) >> 2U) & 0x1FULL) != 2U) return JNI_FALSE;
    if (missCpu.cp0().read(Cp0::kBadVAddr) != 0x00500000ULL) return JNI_FALSE;
    if (missCpu.cp0().read(Cp0::kEntryHi) != 0x00500000ULL) return JNI_FALSE;
    if ((missCpu.cp0().read(Cp0::kContext) & 0x7FFFF0ULL) !=
        ((0x00500000ULL >> 9U) & 0x7FFFF0ULL)) return JNI_FALSE;

    // Diagnostic mode must pause at the first refill, then permit the vector
    // to execute exactly after an explicit resume while keeping future faults latched.
    MipsCpu resumeCpu;
    resumeCpu.reset(0x00500000ULL);
    resumeCpu.setTlbEnabled(true);
    resumeCpu.setHaltOnException(true);
    if (!resumeCpu.step(memory) || !resumeCpu.haltedOnException() ||
        !resumeCpu.lastExceptionTlbRefill()) return JNI_FALSE;
    if (!resumeCpu.resumeTlbRefillHandler() || resumeCpu.haltedOnException())
        return JNI_FALSE;
    if (!resumeCpu.step(memory) || resumeCpu.instructionsExecuted() != 1U ||
        resumeCpu.pc() != 0xFFFFFFFF80000004ULL || resumeCpu.haltedOnException())
        return JNI_FALSE;
    return JNI_TRUE;
}


extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuTlbProtectionSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::MipsCpu;
    using m64plus::n64::Rdram;
    using m64plus::n64::Cp0;

    const auto runFault = [](bool store, std::uint32_t evenEntryLo,
                             std::uint32_t expectedException) -> bool {
        Rdram memory;
        const std::uint32_t bootstrap[] = {
            0x3C080040U, // LUI t0,0x0040: EntryHi VPN2
            0x40885000U, // MTC0 t0,EntryHi
            evenEntryLo, // ADDIU t1,zero,EntryLo0 value
            0x40891000U, // MTC0 t1,EntryLo0
            0x240900C7U, // ADDIU t1,zero, valid/dirty/global odd page
            0x40891800U, // MTC0 t1,EntryLo1
            0x240A0000U, // ADDIU t2,zero,0
            0x40820000U, // MTC0 t2,Index
            0x42000002U, // TLBWI
            0x3C0B8000U, // LUI t3,0x8000
            0x256B0040U, // ADDIU t3,t3,0x40
            0x01600008U, // JR t3 -> sign-extended KSEG0
            0x00000000U  // delay slot
        };
        for (std::uint32_t i = 0; i < sizeof(bootstrap) / sizeof(bootstrap[0]); ++i)
            if (!memory.write32(i * 4U, bootstrap[i])) return false;

        const std::uint32_t code[] = {
            0x3C090040U,                         // LUI t1,0x0040
            store ? 0x240A0055U : 0x8D2A0000U,   // ADDIU t2,zero,0x55 / LW t2,0(t1)
            0xAD2A0000U                          // SW t2,0(t1)
        };
        // For the invalid-page case, the second instruction faults on LW.
        // For the modified-page case, ADDIU completes and SW faults.
        if (!memory.write32(0x40U, code[0]) ||
            !memory.write32(0x44U, code[1]) ||
            !memory.write32(0x48U, code[2])) return false;

        MipsCpu cpu;
        for (unsigned i = 0; i < sizeof(bootstrap) / sizeof(bootstrap[0]); ++i)
            if (!cpu.step(memory)) return false;
        if (cpu.pc() != 0xFFFFFFFF80000040ULL) return false;
        cpu.setTlbEnabled(true);

        const unsigned maxSteps = store ? 3U : 2U;
        for (unsigned i = 0; i < maxSteps; ++i)
            if (!cpu.step(memory)) return false;
        const std::uint64_t cause = cpu.cp0().read(Cp0::kCause);
        return cpu.pc() == 0xFFFFFFFF80000180ULL &&
               ((cause >> 2U) & 0x1FULL) == expectedException &&
               cpu.cp0().read(Cp0::kBadVAddr) == 0x00400000ULL &&
               cpu.cp0().exceptionLevel();
    };

    // V=0 on the even page must raise TLBL (ExcCode 2).
    if (!runFault(false, 0x00000085U, 2U)) return JNI_FALSE;
    // V=1,D=0 on the even page must raise TLB Modification (ExcCode 1).
    if (!runFault(true, 0x00000083U, 1U)) return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeBusSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::Bus;
    using m64plus::n64::BusRegion;
    Bus bus;
    if (bus.region(0x00001000U) != BusRegion::Rdram ||
        bus.region(0x04000000U) != BusRegion::SpDmem ||
        bus.region(0x04001000U) != BusRegion::SpImem ||
        bus.region(Bus::kSpRegBase) != BusRegion::SpRegisters ||
        bus.region(0x04002000U) != BusRegion::Unmapped)
        return JNI_FALSE;

    constexpr std::uint32_t rdramAddress = 0x00000100U;
    constexpr std::uint64_t pattern = 0x1122334455667788ULL;
    std::uint64_t actual = 0;
    if (!bus.write64(rdramAddress, pattern) ||
        !bus.read64(rdramAddress, actual) || actual != pattern)
        return JNI_FALSE;

    constexpr std::uint32_t dmemAddress = Bus::kSpDmemBase + 0x20U;
    constexpr std::uint32_t imemAddress = Bus::kSpImemBase + 0x20U;
    if (!bus.write32(dmemAddress, 0xA1B2C3D4U) ||
        !bus.write32(imemAddress, 0x10203040U))
        return JNI_FALSE;
    std::uint32_t dmem = 0;
    std::uint32_t imem = 0;
    if (!bus.read32(dmemAddress, dmem) || dmem != 0xA1B2C3D4U ||
        !bus.read32(imemAddress, imem) || imem != 0x10203040U)
        return JNI_FALSE;

    // Adjacent SP memories must remain independent.
    if (!bus.read32(dmemAddress, dmem) || dmem == imem) return JNI_FALSE;
    // MI MMIO: mode, fixed version, interrupt status and write-one mask pairs.
    std::uint32_t mi = 0;
    if (bus.region(Bus::kMiBase) != BusRegion::MiRegisters ||
        !bus.read32(Bus::kMiVersion, mi) || mi != Bus::kMiVersionValue ||
        !bus.write32(Bus::kMiMode, 0xFFFFFFFFU) ||
        !bus.read32(Bus::kMiMode, mi) || mi != 0x7FU)
        return JNI_FALSE;
    bus.setMiInterrupt(0, true); // SP interrupt
    bus.setMiInterrupt(4, true); // PI interrupt
    if (!bus.read32(Bus::kMiInterrupt, mi) || mi != 0x11U) return JNI_FALSE;
    if (!bus.write32(Bus::kMiInterruptMask, (1U << 1U) | (1U << 9U)) ||
        bus.miInterruptMask() != 0x11U)
        return JNI_FALSE;
    if (!bus.write32(Bus::kMiInterruptMask, (1U << 0U) | (1U << 8U)) ||
        bus.miInterruptMask() != 0U)
        return JNI_FALSE;
    if (!bus.write32(Bus::kMiInterruptMask, 0xFFFFFFFFU) ||
        bus.miInterruptMask() != 0x3FU)
        return JNI_FALSE;

    // SP MMIO registers: masks, status command bits and semaphore behavior.
    std::uint32_t sp = 0;
    if (!bus.write32(Bus::kSpMemAddr, 0xFFFFFFFFU) ||
        !bus.read32(Bus::kSpMemAddr, sp) || sp != 0x1FFFU) return JNI_FALSE;
    if (!bus.write32(Bus::kSpDramAddr, 0xFFFFFFFFU) ||
        !bus.read32(Bus::kSpDramAddr, sp) || sp != 0x00FFFFFFU) return JNI_FALSE;
    if (!bus.read32(Bus::kSpStatus, sp) || sp != Bus::kSpHalt) return JNI_FALSE;
    if (!bus.write32(Bus::kSpStatus, 1U) ||
        !bus.read32(Bus::kSpStatus, sp) || (sp & Bus::kSpHalt) != 0) return JNI_FALSE;
    if (!bus.write32(Bus::kSpStatus, 2U) ||
        !bus.read32(Bus::kSpStatus, sp) || (sp & Bus::kSpHalt) == 0) return JNI_FALSE;
    if (!bus.write32(Bus::kSpSemaphore, 0xFFFFFFFFU) ||
        !bus.read32(Bus::kSpSemaphore, sp) || sp != 0U ||
        !bus.read32(Bus::kSpSemaphore, sp) || sp != 1U ||
        !bus.write32(Bus::kSpSemaphore, 0U) ||
        !bus.read32(Bus::kSpSemaphore, sp) || sp != 0U) return JNI_FALSE;
    if (!bus.write32(Bus::kSpDramAddr, 0U) ||
        !bus.write32(Bus::kSpReadLength, 7U) ||
        !bus.read32(Bus::kSpReadLength, sp) || sp != 7U ||
        !bus.read32(Bus::kSpDmaBusy, sp) || sp != 0U) return JNI_FALSE;

    // SP DMA: two 8-byte rows from RDRAM into DMEM/IMEM across the bank bit.
    for (std::uint32_t i = 0; i < 8U; ++i) {
        if (!bus.write8(0x300U + i, static_cast<std::uint8_t>(0x10U + i)) ||
            !bus.write8(0x310U + i, static_cast<std::uint8_t>(0x80U + i)))
            return JNI_FALSE;
    }
    if (!bus.write32(Bus::kSpMemAddr, 0x0FF8U) ||
        !bus.write32(Bus::kSpDramAddr, 0x300U) ||
        !bus.write32(Bus::kSpReadLength, 0x00801007U))
        return JNI_FALSE; // 8-byte rows, count=2, skip=8
    for (std::uint32_t i = 0; i < 8U; ++i) {
        std::uint8_t byte = 0;
        if (!bus.read8(Bus::kSpDmemBase + 0xFF8U + i, byte) ||
            byte != static_cast<std::uint8_t>(0x10U + i))
            return JNI_FALSE;
        if (!bus.read8(Bus::kSpImemBase + i, byte) ||
            byte != static_cast<std::uint8_t>(0x80U + i))
            return JNI_FALSE;
    }
    if (!bus.read32(Bus::kSpMemAddr, sp) || sp != 0x1008U ||
        !bus.read32(Bus::kSpDramAddr, sp) || sp != 0x320U ||
        !bus.read32(Bus::kSpDmaBusy, sp) || sp != 0U)
        return JNI_FALSE;

    // Reverse DMA copies the same SP rows back into a separate RDRAM range.
    if (!bus.write32(Bus::kSpMemAddr, 0x0FF8U) ||
        !bus.write32(Bus::kSpDramAddr, 0x400U) ||
        !bus.write32(Bus::kSpWriteLength, 0x001007U))
        return JNI_FALSE;
    for (std::uint32_t i = 0; i < 8U; ++i) {
        std::uint8_t byte = 0;
        if (!bus.read8(0x400U + i, byte) ||
            byte != static_cast<std::uint8_t>(0x10U + i))
            return JNI_FALSE;
        if (!bus.read8(0x410U + i, byte) ||
            byte != static_cast<std::uint8_t>(0x80U + i))
            return JNI_FALSE;
    }
    // An out-of-range DMA is rejected before changing either memory.
    if (!bus.write32(Bus::kSpMemAddr, 0U) ||
        !bus.write32(Bus::kSpDramAddr, 0x007FFFFCU) ||
        bus.write32(Bus::kSpReadLength, 7U))
        return JNI_FALSE;

    // Accesses crossing a region boundary and unsupported MMIO widths fail safely.
    if (bus.read32(Bus::kSpDmemBase + 0x0FFFU, dmem) ||
        bus.write32(Bus::kMiVersion, 0xFFFFFFFFU) == false ||
        bus.write8(Bus::kMiMode, 0xFFU))
        return JNI_FALSE;
    // AI DMA copies big-endian signed stereo PCM from RDRAM into the host FIFO.
    if (!bus.rdram().write16(0x500U, 0x1234U) ||
        !bus.rdram().write16(0x502U, 0xFEDCU) ||
        !bus.write32(Bus::kAiDramAddr, 0x500U) ||
        !bus.write32(Bus::kAiDacRate, 0x0BB7U) ||
        !bus.write32(Bus::kAiLength, 4U))
        return JNI_FALSE;
    std::uint32_t aiStatus = 0U;
    if (!bus.read32(Bus::kAiStatus, aiStatus) ||
        (aiStatus & Bus::kAiStatusDmaBusy) == 0U ||
        bus.aiSampleRate() != 16227U)
        return JNI_FALSE;
    std::int16_t audioSamples[2]{};
    if (bus.readAiSamples(audioSamples, 2U) != 2U ||
        audioSamples[0] != 0x1234 || audioSamples[1] != static_cast<std::int16_t>(0xFEDCU))
        return JNI_FALSE;
    if (!bus.read32(Bus::kAiStatus, aiStatus) ||
        (aiStatus & Bus::kAiStatusDmaBusy) != 0U)
        return JNI_FALSE;
    if (!bus.read32(Bus::kMiInterrupt, mi) || (mi & (1U << 2U)) == 0U)
        return JNI_FALSE;
    if (!bus.write32(Bus::kAiStatus, 0U) ||
        !bus.read32(Bus::kMiInterrupt, mi) || (mi & (1U << 2U)) != 0U)
        return JNI_FALSE;

    bus.reset();
    if (!bus.read64(rdramAddress, actual) || actual != 0 ||
        !bus.read32(dmemAddress, dmem) || dmem != 0)
        return JNI_FALSE;
    return JNI_TRUE;
}



extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuMiInterruptSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::Bus;
    using m64plus::n64::MipsCpu;
    using m64plus::n64::Cp0;

    // Enable IE + IM2 (MI external interrupt), then verify MI reaches Cause.IP2.
    Bus bus;
    const std::uint32_t program[] = {
        0x24080401U, // ADDIU t0,zero,0x0401: Status.IE | Status.IM2
        0x40886000U, // MTC0 t0,Status
        0x24091234U  // ADDIU t1,zero,0x1234 (must be interrupted before execution)
    };
    for (std::uint32_t i = 0; i < 3U; ++i)
        if (!bus.write32(Bus::kSpImemBase + i * 4U, program[i])) return JNI_FALSE;
    bus.setMiInterrupt(0, true);
    if (!bus.write32(Bus::kMiInterruptMask, 1U << 1U)) return JNI_FALSE;

    MipsCpu cpu;
    cpu.reset(Bus::kSpImemBase);
    if (!cpu.step(bus) || !cpu.step(bus) || !cpu.step(bus)) return JNI_FALSE;
    const std::uint64_t cause = cpu.cp0().read(Cp0::kCause);
    if (cpu.pc() != 0xFFFFFFFF80000180ULL ||
        ((cause >> 2U) & 0x1FULL) != 0U ||
        (cause & (1ULL << 10U)) == 0 ||
        cpu.cp0().read(Cp0::kEpc) != Bus::kSpImemBase + 8U ||
        cpu.reg(9) != 0U || !cpu.cp0().exceptionLevel())
        return JNI_FALSE;

    // An interrupt asserted after a branch must wait until its delay slot completes.
    Bus delayBus;
    const std::uint32_t delayProgram[] = {
        0x10000001U, // BEQ zero,zero,+1 -> target 8; delay slot at 4
        0x240A0055U, // ADDIU t2,zero,0x55
        0x240B0066U  // target instruction, must not execute before interrupt
    };
    for (std::uint32_t i = 0; i < 3U; ++i)
        if (!delayBus.write32(Bus::kSpImemBase + i * 4U, delayProgram[i]))
            return JNI_FALSE;
    MipsCpu delayCpu;
    delayCpu.reset(Bus::kSpImemBase);
    if (!delayCpu.step(delayBus)) return JNI_FALSE; // branch schedules delay slot
    delayBus.setMiInterrupt(0, true);
    if (!delayBus.write32(Bus::kMiInterruptMask, 1U << 1U)) return JNI_FALSE;
    if (!delayCpu.step(delayBus)) return JNI_FALSE; // delay slot is not interrupted
    if (delayCpu.reg(10) != 0x55U || delayCpu.pc() != Bus::kSpImemBase + 8U)
        return JNI_FALSE;
    if (!delayCpu.step(delayBus)) return JNI_FALSE; // interrupt now accepted
    const std::uint64_t delayCause = delayCpu.cp0().read(Cp0::kCause);
    if (delayCpu.pc() != 0xFFFFFFFF80000180ULL ||
        ((delayCause >> 2U) & 0x1FULL) != 0U ||
        (delayCause & (1ULL << 31U)) != 0 ||
        delayCpu.cp0().read(Cp0::kEpc) != Bus::kSpImemBase + 8U ||
        delayCpu.reg(11) != 0U)
        return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCpuBusIntegrationSelfTest(JNIEnv*, jclass) {
    using m64plus::n64::Bus;
    using m64plus::n64::MipsCpu;
    using m64plus::n64::Cp0;

    // Fetch instructions from SP IMEM; access SP DMEM and RDRAM as data.
    Bus bus;
    const std::uint32_t program[] = {
        0x3C080400U, // LUI t0,0x0400 -> SP DMEM base
        0x24091234U, // ADDIU t1,zero,0x1234
        0xAD090000U, // SW t1,0(t0) -> SP DMEM
        0x8D0A0000U, // LW t2,0(t0) <- SP DMEM
        0xAC0A0100U, // SW t2,0x100(zero) -> RDRAM
        0x8C0B0100U  // LW t3,0x100(zero) <- RDRAM
    };
    for (std::uint32_t i = 0; i < 6U; ++i)
        if (!bus.write32(Bus::kSpImemBase + i * 4U, program[i]))
            return JNI_FALSE;

    MipsCpu cpu;
    cpu.reset(Bus::kSpImemBase);
    for (unsigned i = 0; i < 6U; ++i)
        if (!cpu.step(bus)) return JNI_FALSE;

    std::uint32_t dmem = 0;
    std::uint32_t rdram = 0;
    if (!bus.read32(Bus::kSpDmemBase, dmem) || dmem != 0x1234U ||
        !bus.read32(0x100U, rdram) || rdram != 0x1234U ||
        cpu.reg(10) != 0x1234ULL || cpu.reg(11) != 0x1234ULL ||
        cpu.instructionsExecuted() != 6U)
        return JNI_FALSE;

    // An unmapped data access must be delivered as a Bus Data exception.
    Bus faultBus;
    const std::uint32_t faultProgram[] = {
        0x3C080430U, // LUI t0,0x0430 -> unmapped physical region
        0x8D090000U  // LW t1,0(t0)
    };
    if (!faultBus.write32(Bus::kSpImemBase, faultProgram[0]) ||
        !faultBus.write32(Bus::kSpImemBase + 4U, faultProgram[1]))
        return JNI_FALSE;
    MipsCpu faultCpu;
    faultCpu.reset(Bus::kSpImemBase);
    if (!faultCpu.step(faultBus) || !faultCpu.step(faultBus))
        return JNI_FALSE;
    const std::uint64_t cause = faultCpu.cp0().read(Cp0::kCause);
    if (faultCpu.pc() != 0xFFFFFFFF80000180ULL ||
        ((cause >> 2U) & 0x1FULL) != 7U ||
        faultCpu.cp0().read(Cp0::kBadVAddr) != 0x04300000ULL ||
        !faultCpu.cp0().exceptionLevel())
        return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeLoadCartridge(
        JNIEnv* env, jclass, jlong handle, jbyteArray romData) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr || romData == nullptr) return JNI_FALSE;
    const jsize length = env->GetArrayLength(romData);
    if (length < 0 || static_cast<std::size_t>(length) >
            m64plus::n64::Bus::kMaxCartridgeSize) return JNI_FALSE;
    jbyte* bytes = env->GetByteArrayElements(romData, nullptr);
    if (bytes == nullptr) return JNI_FALSE;
    const bool loaded = machine->bus().loadCartridge(
            reinterpret_cast<const std::uint8_t*>(bytes),
            static_cast<std::size_t>(length));
    env->ReleaseByteArrayElements(romData, bytes, JNI_ABORT);
    return loaded ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_jsr_m64plus_MainActivity_nativeReadAiSamples(
        JNIEnv* env, jclass, jlong handle, jshortArray output) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr || output == nullptr) return 0;
    const jsize length = env->GetArrayLength(output);
    if (length <= 0) return 0;
    jshort* samples = env->GetShortArrayElements(output, nullptr);
    if (samples == nullptr) return 0;
    std::fill(samples, samples + length, static_cast<jshort>(0));
    const std::size_t read = machine->bus().readAiSamples(
            reinterpret_cast<std::int16_t*>(samples), static_cast<std::size_t>(length));
    env->ReleaseShortArrayElements(output, samples, 0);
    return static_cast<jint>(read);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_jsr_m64plus_MainActivity_nativeGetAiSampleRate(JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    return machine == nullptr ? 32000 :
            static_cast<jint>(machine->bus().aiSampleRate());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_jsr_m64plus_MainActivity_nativeRunCpuSlice(
        JNIEnv*, jclass, jlong handle, jint instructionBudget) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr || instructionBudget <= 0) return 0;
    constexpr jint kMaximumSlice = 4096;
    const jint boundedBudget = instructionBudget > kMaximumSlice
            ? kMaximumSlice : instructionBudget;
    const std::size_t executed = machine->runCpuInstructions(
            static_cast<std::size_t>(boundedBudget));
    return static_cast<jint>(executed);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_jsr_m64plus_MainActivity_nativeRunRspSlice(
        JNIEnv*, jclass, jlong handle, jint instructionBudget) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr || instructionBudget <= 0) return 0;
    constexpr jint kMaximumSlice = 4096;
    const jint boundedBudget = instructionBudget > kMaximumSlice
            ? kMaximumSlice : instructionBudget;
    const std::size_t executed = machine->runRsp(
            static_cast<std::size_t>(boundedBudget));
    // Report the first RSP interpreter fault to Logcat without changing the
    // emulation UI or repeatedly flooding the log on subsequent slices.
    static jlong loggedFaultHandle = 0;
    if (machine->rsp().faulted() && loggedFaultHandle != handle) {
        std::uint32_t faultInstruction = 0;
        const std::uint32_t faultPc = machine->rsp().pc();
        const bool instructionReadable = machine->bus().read32(
                m64plus::n64::Bus::kSpImemBase + faultPc, faultInstruction);
        __android_log_print(ANDROID_LOG_ERROR, "M64plus-RSP",
                "RSP fault: PC=0x%03X instruction=%s0x%08X executed=%llu",
                faultPc, instructionReadable ? "" : "unreadable/",
                instructionReadable ? faultInstruction : 0U,
                static_cast<unsigned long long>(
                        machine->rsp().instructionsExecuted()));
        loggedFaultHandle = handle;
    }
    return static_cast<jint>(executed);
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_jsr_m64plus_MainActivity_nativeGetDiagnosticLog(
        JNIEnv* env, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return env->NewStringUTF("Máquina nula.");

    const auto& rsp = machine->rsp();
    const std::uint32_t rspPc = rsp.pc();
    std::uint32_t instruction = 0;
    const bool readable = machine->bus().read32(
            m64plus::n64::Bus::kSpImemBase + rspPc, instruction);
    std::ostringstream report;
    const auto& cpu = machine->cpu();
    // Capture the raw MI interrupt sources and mask alongside CP0 Cause/Status.
    // Cause.IP2 only reports the aggregated MI line; these registers identify
    // which N64 device is asserting it.
    std::uint32_t miInterrupt = 0;
    std::uint32_t miInterruptMask = 0;
    machine->bus().read32(m64plus::n64::Bus::kMiInterrupt, miInterrupt);
    machine->bus().read32(m64plus::n64::Bus::kMiInterruptMask, miInterruptMask);
    report << "MI interrupt=0x" << std::hex << miInterrupt
           << " mask=0x" << miInterruptMask
           << " pending=0x" << (miInterrupt & miInterruptMask)
           << " sources[SP,SI,AI,VI,PI,DP]=";
    for (unsigned source = 0; source < 6U; ++source)
        report << ((miInterrupt & (1U << source)) != 0U ? '1' : '0');
    report << " enabled=";
    for (unsigned source = 0; source < 6U; ++source)
        report << ((miInterruptMask & (1U << source)) != 0U ? '1' : '0');
    report << " CP0_Status=0x" << cpu.cp0().read(m64plus::n64::Cp0::kStatus)
           << " CP0_Cause=0x" << cpu.cp0().read(m64plus::n64::Cp0::kCause)
           << " CP0_Config=0x" << cpu.cp0().read(m64plus::n64::Cp0::kConfig)
           << std::dec << "\n";
    report << "CPU PC=0x" << std::hex << cpu.pc() << std::dec
           << " instrucoes=" << cpu.instructionsExecuted() << "\n";
    const auto& eret = cpu.lastExceptionReturn();
    report << "CPU ERET snapshot: present=" << (eret.valid ? "true" : "false");
    if (eret.valid) {
        report << " instructionPC=0x" << std::hex << eret.instructionPc
               << " targetPC=0x" << eret.targetPc
               << " Status=0x" << eret.status
               << " Cause=0x" << eret.cause
               << " EPC=0x" << eret.epc
               << " EntryHi=0x" << eret.entryHi
               << " Index=0x" << eret.index
               << " ASID=0x" << static_cast<unsigned>(eret.asid)
               << " TLBProbe=" << std::dec << eret.tlbProbeIndex
               << " TLBResult=" << static_cast<unsigned>(eret.tlbResult)
               << " Physical=0x" << std::hex << eret.physicalAddress;
    }
    report << std::dec << "\n";
    report << "CPU exception: present=" << (cpu.hasLastException() ? "true" : "false")
           << " code=" << std::dec << static_cast<unsigned>(cpu.lastExceptionCode())
           << " tlbRefill=" << (cpu.lastExceptionTlbRefill() ? "true" : "false")
           << " halted=" << (cpu.haltedOnException() ? "true" : "false") << "\n";
    if (cpu.hasLastException()) {
        report << "CPU exception detail: PC=0x" << std::hex << cpu.lastExceptionPc()
               << " instruction=0x" << cpu.lastExceptionInstruction()
               << " fetchAddress=0x" << cpu.lastExceptionPhysicalAddress()
               << " Cause=0x" << cpu.lastExceptionCause()
               << " EPC=0x" << cpu.lastExceptionEpc()
               << " Status=0x" << cpu.lastExceptionStatus()
               << " BadVAddr=0x" << cpu.lastExceptionBadVAddr() << std::dec << "\n";
    }
    report << "CPU first non-interrupt fault: present="
           << (cpu.hasFirstNonInterruptException() ? "true" : "false");
    if (cpu.hasFirstNonInterruptException()) {
        report << " code=" << std::dec << static_cast<unsigned>(cpu.firstFaultCode())
               << " PC=0x" << std::hex << cpu.firstFaultPc()
               << " instruction=0x" << cpu.firstFaultInstruction()
               << " fetchAddress=0x" << cpu.firstFaultPhysicalAddress()
               << " Cause=0x" << cpu.firstFaultCause()
               << " EPC=0x" << cpu.firstFaultEpc()
               << " BadVAddr=0x" << cpu.firstFaultBadVAddr() << std::dec;
        report << "\nFirst-fault fetch TLB: checked=" << cpu.firstFaultTlbChecked()
               << " probeIndex=" << cpu.firstFaultTlbProbeIndex()
               << " ASID=0x" << std::hex << static_cast<unsigned>(cpu.firstFaultTlbAsid())
               << " result=" << std::dec << static_cast<unsigned>(cpu.firstFaultTlbResult())
               << " (0=Success,1=Miss,2=Invalid,3=Modified)";
        report << "\nFirst-fault CP0: EntryHi=0x" << std::hex << cpu.firstFaultEntryHi()
               << " Context=0x" << cpu.firstFaultContext()
               << " XContext=0x" << cpu.firstFaultXContext()
               << " PageMask=0x" << cpu.firstFaultPageMask()
               << " EntryLo0=0x" << cpu.firstFaultEntryLo0()
               << " EntryLo1=0x" << cpu.firstFaultEntryLo1() << std::dec;
        report << "\nCPU registers at first fault:";
        for (unsigned i = 0; i < 32U; ++i)
            report << " r" << std::dec << i << "=0x" << std::hex << cpu.firstFaultRegister(i);
        report << std::dec << "\nCPU instructions before first fault:";
        m64plus::n64::InstructionSnapshot faultInstruction{};
        for (std::size_t i = 0; i < cpu.firstFaultInstructionCount(); ++i) {
            if (!cpu.readFirstFaultInstruction(i, faultInstruction)) continue;
            report << "\n  PC=0x" << std::hex << faultInstruction.pc
                   << " instr=0x" << faultInstruction.instruction
                   << " t0=0x" << faultInstruction.t0
                   << " t1=0x" << faultInstruction.t1
                   << " v0=0x" << faultInstruction.v0
                   << " v1=0x" << faultInstruction.v1
                   << " a0=0x" << faultInstruction.a0
                   << " a1=0x" << faultInstruction.a1
                   << " sp=0x" << faultInstruction.sp
                   << " ra=0x" << faultInstruction.ra;
        }
        report << std::dec << "\nTLB entries at first fault:";
        m64plus::n64::TlbEntryData faultEntry{};
        for (std::size_t i = 0; i < 32U; ++i) {
            if (!cpu.readFirstFaultTlbEntry(i, faultEntry) || !faultEntry.occupied) continue;
            report << "\n  index=" << std::dec << i << " VPN2=0x" << std::hex
                   << faultEntry.virtualPairBase << " ASID=0x" << static_cast<unsigned>(faultEntry.asid)
                   << " PageMask=0x" << faultEntry.pageMask
                   << " PFN0=0x" << faultEntry.evenPfn << " PFN1=0x" << faultEntry.oddPfn
                   << " V0=" << faultEntry.evenValid << " V1=" << faultEntry.oddValid
                   << " D0=" << faultEntry.evenDirty << " D1=" << faultEntry.oddDirty
                   << " G=" << faultEntry.global;
        }
    }
    report << std::dec << "\nCPU primeiras instruções após reset (até 64):";
    if (cpu.initialInstructionTraceCount() == 0U) report << " nenhuma capturada";
    for (std::size_t i = 0; i < cpu.initialInstructionTraceCount(); ++i) {
        m64plus::n64::InstructionSnapshot instruction{};
        if (!cpu.readInitialInstruction(i, instruction)) continue;
        report << "\n  #" << std::dec << i
               << " PC=0x" << std::hex << instruction.pc
               << " instr=0x" << instruction.instruction
               << " t0=0x" << instruction.t0
               << " t1=0x" << instruction.t1
               << " v0=0x" << instruction.v0
               << " a0=0x" << instruction.a0
               << " sp=0x" << instruction.sp
               << " ra=0x" << instruction.ra;
    }
    // The first-instruction trace is useful for boot, but it becomes stale
    // after 64 instructions. Also expose the newest ring-buffer entries so
    // diagnostics can follow IPL3 progress and identify repeated guest PCs.
    std::size_t instructionHistoryCount = 0;
    m64plus::n64::InstructionSnapshot recentInstruction{};
    while (instructionHistoryCount < m64plus::n64::MipsCpu::kInstructionHistoryCount &&
           cpu.readInstruction(instructionHistoryCount, recentInstruction)) {
        ++instructionHistoryCount;
    }
    const std::size_t recentInstructionStart =
            instructionHistoryCount > 32U ? instructionHistoryCount - 32U : 0U;
    report << std::dec << "\nCPU últimas instruções ("
           << (instructionHistoryCount - recentInstructionStart) << " de "
           << instructionHistoryCount << " capturadas):";
    for (std::size_t i = recentInstructionStart; i < instructionHistoryCount; ++i) {
        if (!cpu.readInstruction(i, recentInstruction)) break;
        report << "\n  #" << std::dec << i
               << " PC=0x" << std::hex << recentInstruction.pc
               << " instr=0x" << recentInstruction.instruction
               << " t0=0x" << recentInstruction.t0
               << " t1=0x" << recentInstruction.t1
               << " a0=0x" << recentInstruction.a0
               << " s6=0x" << recentInstruction.s6
               << " sp=0x" << recentInstruction.sp
               << " ra=0x" << recentInstruction.ra;
    }
    report << std::dec << "\n";
    m64plus::n64::InstructionSnapshot refillInstruction{};
    std::size_t refillInstructionCount = 0;
    while (refillInstructionCount < m64plus::n64::MipsCpu::kRefillTraceCount &&
           cpu.readRefillInstruction(refillInstructionCount, refillInstruction)) {
        ++refillInstructionCount;
    }
    const std::size_t firstRefillInstruction =
            refillInstructionCount > 16U ? refillInstructionCount - 16U : 0U;
    report << "\nTLB refill handler instructions (last 16 of "
           << std::dec << refillInstructionCount << "):";
    for (std::size_t i = firstRefillInstruction; i < refillInstructionCount; ++i) {
        if (!cpu.readRefillInstruction(i, refillInstruction)) break;
        report << "\n  PC=0x" << std::hex << refillInstruction.pc
               << " instr=0x" << refillInstruction.instruction
               << " t0=0x" << refillInstruction.t0
               << " t1=0x" << refillInstruction.t1
               << " v0=0x" << refillInstruction.v0
               << " a0=0x" << refillInstruction.a0
               << " a1=0x" << refillInstruction.a1
               << " k0=0x" << refillInstruction.k0
               << " k1=0x" << refillInstruction.k1
               << " t2=0x" << refillInstruction.t2
               << " t8=0x" << refillInstruction.t8
               << " sp=0x" << refillInstruction.sp
               << " ra=0x" << refillInstruction.ra;
    }
    m64plus::n64::MemoryReadSnapshot refillRead{};
    std::size_t refillReadCount = 0;
    while (refillReadCount < m64plus::n64::MipsCpu::kMemoryReadHistoryCount &&
           cpu.readMemoryRead(refillReadCount, refillRead)) {
        ++refillReadCount;
    }
    const std::size_t firstRefillRead =
            refillReadCount > 24U ? refillReadCount - 24U : 0U;
    report << "\nCPU SI/PIF memory reads (last 24 of "
           << std::dec << refillReadCount << "):";
    for (std::size_t i = firstRefillRead; i < refillReadCount; ++i) {
        if (!cpu.readMemoryRead(i, refillRead)) break;
        report << "\n  PC=0x" << std::hex << refillRead.pc
               << " instr=0x" << refillRead.instruction
               << " VA=0x" << refillRead.virtualAddress
               << " PA=0x" << refillRead.physicalAddress
               << " base=r" << std::dec << refillRead.baseRegister
               << ":0x" << std::hex << refillRead.baseValue
               << " target=r" << std::dec << refillRead.targetRegister
               << " value=0x" << std::hex << refillRead.loadedValue;
        for (std::size_t contextIndex = 0;
             contextIndex < refillRead.instructionContextCount; ++contextIndex) {
            const std::size_t base = contextIndex * 14U;
            report << "\n    ctx#" << std::dec << contextIndex
                   << " PC=0x" << std::hex << refillRead.instructionContext[base]
                   << " instr=0x" << refillRead.instructionContext[base + 1U]
                   << " t0=0x" << refillRead.instructionContext[base + 2U]
                   << " t1=0x" << refillRead.instructionContext[base + 3U]
                   << " v0=0x" << refillRead.instructionContext[base + 4U]
                   << " v1=0x" << refillRead.instructionContext[base + 5U]
                   << " a0=0x" << refillRead.instructionContext[base + 6U]
                   << " k0=0x" << refillRead.instructionContext[base + 7U]
                   << " k1=0x" << refillRead.instructionContext[base + 8U]
                   << " t2=0x" << refillRead.instructionContext[base + 9U]
                   << " t8=0x" << refillRead.instructionContext[base + 10U]
                   << " sp=0x" << refillRead.instructionContext[base + 11U]
                   << " ra=0x" << refillRead.instructionContext[base + 12U]
                   << " a1=0x" << refillRead.instructionContext[base + 13U];
        }
    }
    report << "\nCPU TLB: EntryHi=0x" << std::hex
           << cpu.cp0().read(m64plus::n64::Cp0::kEntryHi)
           << " EntryLo0=0x" << cpu.cp0().read(m64plus::n64::Cp0::kEntryLo0)
           << " EntryLo1=0x" << cpu.cp0().read(m64plus::n64::Cp0::kEntryLo1)
           << " Context=0x" << cpu.cp0().read(m64plus::n64::Cp0::kContext)
           << " Index=0x" << cpu.cp0().read(m64plus::n64::Cp0::kIndex)
           << " Random=0x" << cpu.cp0().read(m64plus::n64::Cp0::kRandom) << std::dec << "\n";
    report << std::dec << "\nCPU TLB atual (entradas ocupadas):";
    for (std::size_t i = 0; i < 32U; ++i) {
        m64plus::n64::TlbEntryData entry{};
        if (!cpu.readTlbEntry(i, entry) || !entry.occupied) continue;
        const bool meaningfulEntry = entry.evenValid || entry.oddValid ||
                entry.evenPfn != 0U || entry.oddPfn != 0U ||
                entry.pageMask != 0U ||
                entry.virtualPairBase != 0xC00000FF80000000ULL;
        if (!meaningfulEntry) continue;
        report << "\n  index=" << std::dec << i
               << " VPN2=0x" << std::hex << entry.virtualPairBase
               << " ASID=0x" << static_cast<unsigned>(entry.asid)
               << " PageMask=0x" << entry.pageMask
               << " PFN0=0x" << entry.evenPfn << " PFN1=0x" << entry.oddPfn
               << " V0=" << std::dec << entry.evenValid
               << " V1=" << entry.oddValid
               << " D0=" << entry.evenDirty << " D1=" << entry.oddDirty
               << " G=" << entry.global;
    }
    std::uint32_t cartridgeEntry = 0;
    if (machine->bus().read32(m64plus::n64::Bus::kCartridgeBase + 8U, cartridgeEntry)) {
        report << "ROM entrypoint=0x" << std::hex << cartridgeEntry
               << " physical=0x" << (cartridgeEntry & 0x1FFFFFFFU) << std::dec << "\n";
    }
    report << "RSP halted=" << (rsp.halted() ? "true" : "false")
           << " faulted=" << (rsp.faulted() ? "true" : "false")
           << " PC=0x" << std::hex << rspPc << std::dec
           << " instrucoes=" << rsp.instructionsExecuted() << "\n";
    report << "RSP instrucao em IMEM=";
    if (readable) report << "0x" << std::hex << instruction;
    else report << "ilegivel";
    report << std::dec << "\n";
    report << "ROM bytes=" << machine->bus().cartridgeSize() << "\n";
    report << "Framebuffer: ";
    const auto& image = machine->rdp().colorImage;
    report << "hasColorImage=" << (machine->rdp().hasColorImage ? "true" : "false")
           << " format=" << image.format << " size=" << image.size
           << " width=" << image.width << " address=0x"
           << std::hex << image.address << std::dec << "\n";
    const std::string value = report.str();
    return env->NewStringUTF(value.c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_jsr_m64plus_MainActivity_nativeRunRdpSlice(
        JNIEnv*, jclass, jlong handle, jint commandBudget) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr || commandBudget <= 0) return 0;
    constexpr jint kMaximumSlice = 1024;
    const jint boundedBudget = commandBudget > kMaximumSlice
            ? kMaximumSlice : commandBudget;
    return static_cast<jint>(machine->runRdp(
            static_cast<std::size_t>(boundedBudget)));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeBootCartridgeHle(
        JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return JNI_FALSE;
    if (!machine->bootCartridgeHle()) return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeBootCartridgeIpl3Hle(
        JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return JNI_FALSE;
    if (!machine->bootCartridgeIpl3Hle()) return JNI_FALSE;
    return JNI_TRUE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_jsr_m64plus_MainActivity_nativeCreateMachine(JNIEnv*, jclass) {
    auto* machine = new (std::nothrow) m64plus::n64::N64Machine();
    return static_cast<jlong>(reinterpret_cast<std::uintptr_t>(machine));
}

extern "C" JNIEXPORT void JNICALL
Java_com_jsr_m64plus_MainActivity_nativeDestroyMachine(JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(static_cast<std::uintptr_t>(handle));
    delete machine;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeResetMachine(JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return JNI_FALSE;
    machine->reset();
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeClearMachine(JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return JNI_FALSE;
    machine->bus().unloadCartridge();
    machine->reset();
    return JNI_TRUE;
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_jsr_m64plus_MainActivity_nativeMachineCpuPc(JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return 0;
    return static_cast<jlong>(machine->cpu().pc());
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_jsr_m64plus_MainActivity_nativeMachineBusDiagnostics(
        JNIEnv* env, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return env->NewStringUTF("Estado do barramento indisponível.");
    using m64plus::n64::Bus;
    const Bus& bus = machine->bus();
    std::ostringstream out;
    out << std::hex << std::setfill('0');
    const auto append = [&](const char* name, std::uint32_t address) {
        std::uint32_t value = 0;
        out << "\n" << name << "[0x" << std::setw(8) << address << "]=0x";
        if (bus.read32(address, value)) out << std::setw(8) << value;
        else out << "UNMAPPED";
    };
    const auto& rsp = machine->rsp();
    const auto& cpu = machine->cpu();
    out << "SP write trace: STATUS count=" << std::dec << bus.spStatusWriteCount()
        << " lastCommand=0x" << std::hex << std::setw(8) << bus.lastSpStatusCommand()
        << " | SP_PC count=" << std::dec << bus.spPcWriteCount()
        << " | MEM_ADDR count=" << bus.spMemAddrWriteCount()
        << " | READ_LENGTH count=" << bus.spReadLengthWriteCount()
        << " | WRITE_LENGTH count=" << bus.spWriteLengthWriteCount() << "\n";
    std::size_t spStoreCount = 0;
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kSpMemoryWriteHistoryCount; ++i) {
        m64plus::n64::MemoryWriteSnapshot write{};
        if (!cpu.readSpMemoryWrite(i, write)) break;
        if (spStoreCount == 0) out << "CPU SP store history (dedicated ring):";
        ++spStoreCount;
        out << "\n  #" << std::dec << spStoreCount
            << " PC=0x" << std::hex << std::setw(16) << write.pc
            << " instr=0x" << std::setw(8) << write.instruction
            << " vaddr=0x" << std::setw(8) << write.virtualAddress
            << " paddr=0x" << std::setw(8) << write.physicalAddress
            << " storeValue=0x" << std::setw(8) << write.observedWord
            << " source=r" << std::dec << write.sourceRegister
            << " sourceValue=0x" << std::hex << std::setw(16) << write.sourceValue;
        for (std::size_t contextIndex = 0;
             contextIndex < write.instructionContextCount; ++contextIndex) {
            const std::size_t base = contextIndex * 14U;
            out << "\n    ctx#" << std::dec << contextIndex
                << " PC=0x" << std::hex << std::setw(16) << write.instructionContext[base]
                << " instr=0x" << std::setw(8) << write.instructionContext[base + 1U]
                << " t0=0x" << std::setw(16) << write.instructionContext[base + 2U]
                << " t1=0x" << std::setw(16) << write.instructionContext[base + 3U]
                << " v0=0x" << std::setw(16) << write.instructionContext[base + 4U]
                << " v1=0x" << std::setw(16) << write.instructionContext[base + 5U]
                << " a0=0x" << std::setw(16) << write.instructionContext[base + 6U]
                << " k0=0x" << std::setw(16) << write.instructionContext[base + 7U]
                << " k1=0x" << std::setw(16) << write.instructionContext[base + 8U]
                << " t2=0x" << std::setw(16) << write.instructionContext[base + 9U]
                << " t8=0x" << std::setw(16) << write.instructionContext[base + 10U]
                << " sp=0x" << std::setw(16) << write.instructionContext[base + 11U]
                << " ra=0x" << std::setw(16) << write.instructionContext[base + 12U]
                << " a1=0x" << std::setw(16) << write.instructionContext[base + 13U];
        }
    }
    if (spStoreCount == 0) out << "CPU SP store history (dedicated ring): none captured";
    out << "\nCPU instructions captured at first idle-loop entry:";
    if (cpu.waitLoopInstructionCount() == 0U) out << " not reached";
    m64plus::n64::InstructionSnapshot waitLoopEntry{};
    for (std::size_t i = 0; i < cpu.waitLoopInstructionCount(); ++i) {
        m64plus::n64::InstructionSnapshot instruction{};
        if (!cpu.readWaitLoopInstruction(i, instruction)) continue;
        out << "\n  PC=0x" << std::hex << std::setw(16) << instruction.pc
            << " instr=0x" << std::setw(8) << instruction.instruction
            << " t0=0x" << std::setw(16) << instruction.t0
            << " t1=0x" << std::setw(16) << instruction.t1
            << " a0=0x" << std::setw(16) << instruction.a0
            << " ra=0x" << std::setw(16) << instruction.ra;
        if (i + 1U == cpu.waitLoopInstructionCount()) waitLoopEntry = instruction;
    }
    if (cpu.waitLoopInstructionCount() != 0U) {
        out << "\nCPU registers at wait-loop entry:"
            << " v0=0x" << std::hex << std::setw(16) << waitLoopEntry.v0
            << " v1=0x" << std::setw(16) << waitLoopEntry.v1
            << " a0=0x" << std::setw(16) << waitLoopEntry.a0
            << " a1=0x" << std::setw(16) << waitLoopEntry.a1
            << " a2=0x" << std::setw(16) << waitLoopEntry.a2
            << " a3=0x" << std::setw(16) << waitLoopEntry.a3
            << " gp=0x" << std::setw(16) << waitLoopEntry.gp
            << " sp=0x" << std::setw(16) << waitLoopEntry.sp
            << " ra=0x" << std::setw(16) << waitLoopEntry.ra
            << " s3=0x" << std::setw(16) << waitLoopEntry.s3
            << " s4=0x" << std::setw(16) << waitLoopEntry.s4
            << " s5=0x" << std::setw(16) << waitLoopEntry.s5
            << " s6=0x" << std::setw(16) << waitLoopEntry.s6
            << " s7=0x" << std::setw(16) << waitLoopEntry.s7;
    }
    // Keep the TLB diagnosis focused: show only the most recent architectural
    // TLB writes, with the CP0 operands that were actually consumed.
    std::size_t tlbWriteCount = 0;
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kTlbHistoryCount; ++i) {
        m64plus::n64::TlbOperationSnapshot operation{};
        if (!cpu.readTlbOperation(i, operation)) break;
        if (operation.operation == 3U || operation.operation == 4U) ++tlbWriteCount;
    }
    if (tlbWriteCount == 0U) {
        out << "\nCPU TLB write history: none captured";
    } else {
        out << "\nCPU TLB write history (last 8):";
        const std::size_t firstWriteToPrint =
                tlbWriteCount > 8U ? tlbWriteCount - 8U : 0U;
        std::size_t writeIndex = 0;
        std::size_t printed = 0;
        for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kTlbHistoryCount; ++i) {
            m64plus::n64::TlbOperationSnapshot operation{};
            if (!cpu.readTlbOperation(i, operation)) break;
            if (operation.operation != 3U && operation.operation != 4U) continue;
            if (writeIndex++ < firstWriteToPrint) continue;
            out << "\n  #" << std::dec << ++printed
                << " op=" << (operation.operation == 3U ? "TLBWI" : "TLBWR")
                << " PC=0x" << std::hex << std::setw(16) << operation.pc
                << " EntryHi=0x" << std::setw(16) << operation.entryHi
                << " EntryLo0=0x" << std::setw(8) << operation.entryLo0
                << " EntryLo1=0x" << std::setw(8) << operation.entryLo1
                << " PageMask=0x" << std::setw(8) << operation.pageMask
                << " Index=0x" << std::setw(8) << operation.index
                << " Random=0x" << std::setw(8) << operation.random
                << " targetIndex=0x" << std::setw(8) << operation.targetIndex
                << " a0=0x" << std::setw(16) << operation.a0
                << " ra=0x" << std::setw(16) << operation.ra;
        }
    }
    std::size_t interruptAckStoreCount = 0;
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kMemoryWriteHistoryCount; ++i) {
        m64plus::n64::MemoryWriteSnapshot write{};
        if (!cpu.readMemoryWrite(i, write)) break;
        // MMIO acknowledgement registers are word-aligned; match their exact
        // address so an unrelated neighboring byte/halfword store is not misreported.
        const bool touchesViCurrent = write.physicalAddress == Bus::kViCurrent;
        const bool touchesPiStatus = write.physicalAddress == Bus::kPiStatus;
        if (!touchesViCurrent && !touchesPiStatus) continue;
        if (interruptAckStoreCount == 0)
            out << "\nCPU VI/PI interrupt acknowledgement stores:";
        ++interruptAckStoreCount;
        if (interruptAckStoreCount > 4U) continue;
        out << "\n  #" << std::dec << interruptAckStoreCount
            << " device=" << (touchesViCurrent ? "VI_CURRENT" : "PI_STATUS")
            << " PC=0x" << std::hex << std::setw(16) << write.pc
            << " instr=0x" << std::setw(8) << write.instruction
            << " vaddr=0x" << std::setw(8) << write.virtualAddress
            << " paddr=0x" << std::setw(8) << write.physicalAddress
            << " readback=0x" << std::setw(8) << write.observedWord
            << " sourceValue=0x" << std::setw(16) << write.sourceValue;
    }
    if (interruptAckStoreCount == 0)
        out << "\nCPU VI/PI interrupt acknowledgement stores: none captured";
    std::size_t piRegisterStoreCount = 0;
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kMemoryWriteHistoryCount; ++i) {
        m64plus::n64::MemoryWriteSnapshot write{};
        if (!cpu.readMemoryWrite(i, write)) break;
        if (write.physicalAddress < Bus::kPiDramAddr ||
            write.physicalAddress > Bus::kPiDomain2Release) continue;
        if (piRegisterStoreCount == 0)
            out << "\nCPU PI DMA register write history:";
        ++piRegisterStoreCount;
        const char* registerName = "PI_REGISTER";
        switch (write.physicalAddress) {
        case Bus::kPiDramAddr: registerName = "PI_DRAM_ADDR"; break;
        case Bus::kPiCartAddr: registerName = "PI_CART_ADDR"; break;
        case Bus::kPiReadLength: registerName = "PI_RD_LEN"; break;
        case Bus::kPiWriteLength: registerName = "PI_WR_LEN"; break;
        case Bus::kPiStatus: registerName = "PI_STATUS"; break;
        default: break;
        }
        out << "\n  #" << std::dec << piRegisterStoreCount
            << " " << registerName
            << " PC=0x" << std::hex << std::setw(16) << write.pc
            << " instr=0x" << std::setw(8) << write.instruction
            << " vaddr=0x" << std::setw(8) << write.virtualAddress
            << " paddr=0x" << std::setw(8) << write.physicalAddress
            << " sourceValue=0x" << std::setw(16) << write.sourceValue
            << " readback=0x" << std::setw(8) << write.observedWord;
    }
    if (piRegisterStoreCount == 0)
        out << "\nCPU PI DMA register write history: none captured";
    std::size_t siPifStoreCount = 0;
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kMemoryWriteHistoryCount; ++i) {
        m64plus::n64::MemoryWriteSnapshot write{};
        if (!cpu.readMemoryWrite(i, write)) break;
        const bool siAddress = write.physicalAddress >= 0x04800000U &&
                write.physicalAddress < 0x04800020U;
        const bool pifAddress = write.physicalAddress >= 0x1FC007C0U &&
                write.physicalAddress < 0x1FC00800U;
        if (!siAddress && !pifAddress) continue;
        if (siPifStoreCount == 0)
            out << "\nCPU SI/PIF store history (including failed bus writes):";
        ++siPifStoreCount;
        const char* device = pifAddress ? "PIF_RAM" :
                (write.physicalAddress == 0x04800000U ? "SI_DRAM_ADDR" :
                 write.physicalAddress == 0x04800004U ? "SI_PIF_ADDR_RD64B" :
                 write.physicalAddress == 0x04800010U ? "SI_PIF_ADDR_WR64B" :
                 write.physicalAddress == 0x04800018U ? "SI_STATUS" : "SI_OTHER");
        out << "\n  #" << std::dec << siPifStoreCount
            << " " << device
            << " PC=0x" << std::hex << std::setw(16) << write.pc
            << " instr=0x" << std::setw(8) << write.instruction
            << " vaddr=0x" << std::setw(8) << write.virtualAddress
            << " paddr=0x" << std::setw(8) << write.physicalAddress
            << " sourceValue=0x" << std::setw(16) << write.sourceValue
            << " readback=0x" << std::setw(8) << write.observedWord;
    }
    if (siPifStoreCount == 0)
        out << "\nCPU SI/PIF store history: none captured";
    std::vector<m64plus::n64::InstructionSnapshot> recentInstructions;
    recentInstructions.reserve(m64plus::n64::MipsCpu::kInstructionHistoryCount);
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kInstructionHistoryCount; ++i) {
        m64plus::n64::InstructionSnapshot instruction{};
        if (!cpu.readInstruction(i, instruction)) break;
        recentInstructions.push_back(instruction);
    }
    out << "\nCPU recent instruction trace (oldest to newest):";
    const std::size_t firstRecent = recentInstructions.size() > 16U
            ? recentInstructions.size() - 16U : 0U;
    if (recentInstructions.empty()) out << " none captured";
    for (std::size_t i = firstRecent; i < recentInstructions.size(); ++i) {
        const auto& instruction = recentInstructions[i];
        out << "\n  PC=0x" << std::hex << std::setw(16) << instruction.pc
            << " instr=0x" << std::setw(8) << instruction.instruction
            << " t0=0x" << std::setw(16) << instruction.t0
            << " t1=0x" << std::setw(16) << instruction.t1
            << " a0=0x" << std::setw(16) << instruction.a0
            << " ra=0x" << std::setw(16) << instruction.ra;
    }
    out << "\nEstado MMIO no momento da parada:"
        << "\nMI interruptMask=0x" << std::setw(8) << bus.miInterruptMask()
        << " pending=" << (bus.miInterruptPending() ? 1 : 0)
        << "\nRSP pc=0x" << std::setw(8) << rsp.pc()
        << " halted=" << (rsp.halted() ? 1 : 0)
        << " faulted=" << (rsp.faulted() ? 1 : 0)
        << " instructions=" << std::dec << rsp.instructionsExecuted() << std::hex
        << "\nCPU CP0 Status=0x" << std::setw(16) << cpu.cp0().read(12U)
        << " Cause=0x" << std::setw(16) << cpu.cp0().read(13U)
        << " Count=0x" << std::setw(16) << cpu.cp0().read(9U);
    append("SP_PC", Bus::kSpPc);
    append("SP_MEM_ADDR", Bus::kSpMemAddr);
    append("SP_DRAM_ADDR", Bus::kSpDramAddr);
    append("SP_READ_LENGTH", Bus::kSpReadLength);
    append("SP_WRITE_LENGTH", Bus::kSpWriteLength);
    append("MI_MODE", Bus::kMiMode);
    append("MI_VERSION", Bus::kMiVersion);
    append("MI_INTR", Bus::kMiInterrupt);
    append("VI_CURRENT", Bus::kViCurrent);
    append("VI_INTR", Bus::kViIntr);
    append("SP_STATUS", Bus::kSpStatus);
    append("SP_DMA_BUSY", Bus::kSpDmaBusy);
    append("DP_STATUS", Bus::kDpStatus);
    append("DP_CURRENT", Bus::kDpCurrent);
    append("DP_END", Bus::kDpEnd);
    append("PI_STATUS", Bus::kPiStatus);
    append("PI_DRAM_ADDR", Bus::kPiDramAddr);
    append("PI_CART_ADDR", Bus::kPiCartAddr);
    append("PI_RD_LEN", Bus::kPiReadLength);
    append("PI_WR_LEN", Bus::kPiWriteLength);
    out << "\nPI DMA execution trace:"
        << " attempts=" << std::dec << bus.piDmaAttemptCount()
        << " successes=" << bus.piDmaSuccessCount()
        << " lastDram=0x" << std::hex << std::setw(8) << bus.piDmaLastDramAddress()
        << " lastCart=0x" << std::setw(8) << bus.piDmaLastCartAddress()
        << " requestedBytes=0x" << std::setw(8) << bus.piDmaLastLength()
        << " copiedBytes=0x" << std::setw(8) << bus.piDmaLastBytesCopied()
        << " failureCode=" << std::dec << bus.piDmaLastFailure()
        << " (0=success,1=dram-align,2=cart-align,3=odd-length,4=cart-below-rom,"
           "5=dram-start-range,6=dram-end-range,7=rom-range,8=rdram-write)";
    out << "\nPI DMA history (oldest to newest):";
    for (std::size_t i = 0; i < bus.piDmaHistorySize(); ++i) {
        m64plus::n64::PiDmaSnapshot dma{};
        if (!bus.readPiDmaHistory(i, dma)) continue;
        out << "\n  #" << std::dec << i
            << " DRAM=0x" << std::hex << std::setw(8) << dma.dramAddress
            << " CART=0x" << std::setw(8) << dma.cartridgeAddress
            << " requested=0x" << std::setw(8) << dma.requestedBytes
            << " copied=0x" << std::setw(8) << dma.copiedBytes
            << " failure=" << std::dec << dma.failureCode;
    }
    out << "\nRDRAM sample around first-fault physical page (0x00340BC0-0x00340BE0):";
    for (std::uint32_t address = 0x00340BC0U; address <= 0x00340BE0U; address += 4U) {
        std::uint32_t word = 0;
        const bool readable = bus.rdram().read32(address, word);
        out << "\n  [0x" << std::hex << std::setw(8) << address << "]="
            << (readable ? "0x" : "unreadable");
        if (readable) out << std::setw(8) << word;
    }
    append("SI_STATUS", Bus::kSiStatus);
    return env->NewStringUTF(out.str().c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_jsr_m64plus_MainActivity_nativeMachineClearCpuException(
        JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine != nullptr) machine->cpu().clearLastException();
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_jsr_m64plus_MainActivity_nativeMachineResumeTlbRefillHandler(
        JNIEnv*, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return JNI_FALSE;
    return machine->resumeTlbRefillHandler() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_jsr_m64plus_MainActivity_nativeMachineCpuExceptionInfo(
        JNIEnv* env, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return nullptr;
    const auto& cpu = machine->cpu();
    // Snapshot architectural state at the exact fault boundary. GPRs are
    // unchanged because a faulting instruction is not retired.
    constexpr jsize kBaseValues = 50;
    constexpr jsize kTlbEntryValues = 7;
    constexpr jsize kTlbHistoryOffset = kBaseValues +
            static_cast<jsize>(m64plus::n64::Tlb::kEntryCount) * kTlbEntryValues;
    constexpr jsize kTlbHistoryEntryValues = 8;
    constexpr jsize kCp0HistoryOffset = kTlbHistoryOffset + 1 +
            static_cast<jsize>(m64plus::n64::MipsCpu::kTlbHistoryCount) *
            kTlbHistoryEntryValues;
    constexpr jsize kCp0HistoryEntryValues = 5;
    constexpr jsize kInstructionHistoryOffset = kCp0HistoryOffset + 1 +
            static_cast<jsize>(m64plus::n64::MipsCpu::kCp0WriteHistoryCount) *
            kCp0HistoryEntryValues;
    constexpr jsize kInstructionHistoryEntryValues = 9;
    constexpr jsize kDiagnosticValues = kInstructionHistoryOffset + 1 +
            static_cast<jsize>(m64plus::n64::MipsCpu::kInstructionHistoryCount) *
            kInstructionHistoryEntryValues;
    constexpr jsize kBootMemoryProbeValues = 18;
    constexpr jsize kMemoryWriteHistoryEntryValues = 10 +
            static_cast<jsize>(m64plus::n64::MemoryWriteSnapshot::kContextInstructionCount) * 14;
    constexpr jsize kMemoryWriteHistoryValues = 1 +
            static_cast<jsize>(m64plus::n64::MipsCpu::kMemoryWriteHistoryCount) *
            kMemoryWriteHistoryEntryValues;
    constexpr jsize kRefillHistoryOffset = kDiagnosticValues + kBootMemoryProbeValues +
            kMemoryWriteHistoryValues;
    constexpr jsize kRefillHistoryValues = 1 +
            static_cast<jsize>(m64plus::n64::MipsCpu::kRefillTraceCount) * 14;
    constexpr jsize kMemoryReadHistoryOffset = kRefillHistoryOffset + kRefillHistoryValues;
    constexpr jsize kMemoryReadHistoryValues = 1 +
            static_cast<jsize>(m64plus::n64::MipsCpu::kMemoryReadHistoryCount) * 8;
    jlong values[kMemoryReadHistoryOffset + kMemoryReadHistoryValues] = {};
    values[0] = static_cast<jlong>(cpu.lastExceptionPc());
    values[1] = static_cast<jlong>(cpu.lastExceptionInstruction());
    values[2] = static_cast<jlong>(cpu.lastExceptionCode());
    values[3] = cpu.hasLastException() ? 1LL : 0LL;
    values[4] = static_cast<jlong>(cpu.lastExceptionCause());
    values[5] = static_cast<jlong>(cpu.lastExceptionEpc());
    values[6] = static_cast<jlong>(cpu.lastExceptionStatus());
    values[7] = static_cast<jlong>(cpu.lastExceptionBadVAddr());
    values[8] = static_cast<jlong>(cpu.lastExceptionPhysicalAddress());
    values[48] = cpu.lastExceptionTlbRefill() ? 1LL : 0LL;
    values[49] = cpu.haltedOnException() ? 1LL : 0LL;
    for (unsigned i = 0; i < 32U; ++i)
        values[9U + i] = static_cast<jlong>(cpu.reg(i));
    values[41] = static_cast<jlong>(cpu.cp0().read(m64plus::n64::Cp0::kEntryHi));
    values[42] = static_cast<jlong>(cpu.cp0().read(m64plus::n64::Cp0::kEntryLo0));
    values[43] = static_cast<jlong>(cpu.cp0().read(m64plus::n64::Cp0::kEntryLo1));
    values[44] = static_cast<jlong>(cpu.cp0().read(m64plus::n64::Cp0::kIndex));
    values[45] = static_cast<jlong>(cpu.cp0().read(m64plus::n64::Cp0::kContext));
    values[46] = static_cast<jlong>(cpu.cp0().read(m64plus::n64::Cp0::kWired));
    values[47] = static_cast<jlong>(cpu.cp0().read(m64plus::n64::Cp0::kRandom));
    // Capture all hardware TLB slots. Each slot stores: occupied, VPN pair,
    // ASID, even PFN, odd PFN, and packed V/D/G flags.
    for (std::size_t i = 0; i < m64plus::n64::Tlb::kEntryCount; ++i) {
        m64plus::n64::TlbEntryData entry{};
        if (!cpu.readTlbEntry(i, entry)) continue;
        const std::size_t offset = static_cast<std::size_t>(kBaseValues) +
                i * static_cast<std::size_t>(kTlbEntryValues);
        values[offset] = entry.occupied ? 1LL : 0LL;
        values[offset + 1U] = static_cast<jlong>(entry.virtualPairBase);
        values[offset + 2U] = static_cast<jlong>(entry.pageMask);
        values[offset + 3U] = static_cast<jlong>(entry.asid);
        values[offset + 4U] = static_cast<jlong>(entry.evenPfn);
        values[offset + 5U] = static_cast<jlong>(entry.oddPfn);
        values[offset + 6U] = (entry.evenValid ? 1LL : 0LL) |
                (entry.oddValid ? 2LL : 0LL) |
                (entry.evenDirty ? 4LL : 0LL) |
                (entry.oddDirty ? 8LL : 0LL) |
                (entry.global ? 16LL : 0LL);
    }
    const std::size_t historyCount = m64plus::n64::MipsCpu::kTlbHistoryCount;
    values[kTlbHistoryOffset] = static_cast<jlong>(historyCount);
    for (std::size_t i = 0; i < historyCount; ++i) {
        m64plus::n64::TlbOperationSnapshot operation{};
        if (!cpu.readTlbOperation(i, operation)) {
            values[kTlbHistoryOffset] = static_cast<jlong>(i);
            break;
        }
        const std::size_t offset = static_cast<std::size_t>(kTlbHistoryOffset + 1) +
                i * static_cast<std::size_t>(kTlbHistoryEntryValues);
        values[offset] = static_cast<jlong>(operation.operation);
        values[offset + 1U] = static_cast<jlong>(operation.pc);
        values[offset + 2U] = static_cast<jlong>(operation.entryHi);
        values[offset + 3U] = static_cast<jlong>(operation.entryLo0);
        values[offset + 4U] = static_cast<jlong>(operation.entryLo1);
        values[offset + 5U] = static_cast<jlong>(operation.index);
        values[offset + 6U] = static_cast<jlong>(operation.random);
        values[offset + 7U] = static_cast<jlong>(operation.pageMask);
    }
    const std::size_t cp0HistoryCount = m64plus::n64::MipsCpu::kCp0WriteHistoryCount;
    values[kCp0HistoryOffset] = static_cast<jlong>(cp0HistoryCount);
    for (std::size_t i = 0; i < cp0HistoryCount; ++i) {
        m64plus::n64::Cp0WriteSnapshot write{};
        if (!cpu.readCp0Write(i, write)) {
            values[kCp0HistoryOffset] = static_cast<jlong>(i);
            break;
        }
        const std::size_t offset = static_cast<std::size_t>(kCp0HistoryOffset + 1) +
                i * static_cast<std::size_t>(kCp0HistoryEntryValues);
        values[offset] = static_cast<jlong>(write.pc);
        values[offset + 1U] = static_cast<jlong>(write.registerIndex);
        values[offset + 2U] = static_cast<jlong>(write.sourceRegister);
        values[offset + 3U] = static_cast<jlong>(write.sourceValue);
        values[offset + 4U] = static_cast<jlong>(write.resultValue);
    }
    const std::size_t instructionHistoryCount =
            m64plus::n64::MipsCpu::kInstructionHistoryCount;
    values[kInstructionHistoryOffset] = static_cast<jlong>(instructionHistoryCount);
    for (std::size_t i = 0; i < instructionHistoryCount; ++i) {
        m64plus::n64::InstructionSnapshot instruction{};
        if (!cpu.readInstruction(i, instruction)) {
            values[kInstructionHistoryOffset] = static_cast<jlong>(i);
            break;
        }
        const std::size_t offset = static_cast<std::size_t>(kInstructionHistoryOffset + 1) +
                i * static_cast<std::size_t>(kInstructionHistoryEntryValues);
        values[offset] = static_cast<jlong>(instruction.pc);
        values[offset + 1U] = static_cast<jlong>(instruction.instruction);
        values[offset + 2U] = static_cast<jlong>(instruction.t0);
        values[offset + 3U] = static_cast<jlong>(instruction.t1);
        values[offset + 4U] = static_cast<jlong>(instruction.v0);
        values[offset + 5U] = static_cast<jlong>(instruction.v1);
        values[offset + 6U] = static_cast<jlong>(instruction.a0);
        values[offset + 7U] = static_cast<jlong>(instruction.k0);
        values[offset + 8U] = static_cast<jlong>(instruction.k1);
        // O histórico comum usa stride 9; mantenha somente os campos legados
        // para não sobrescrever o início da próxima instrução.
    }
    // Compare the two TLB page-table words with the original cartridge bytes.
    // This does not modify emulated memory or alter TLB validity.
    const std::uint32_t probe0 = 0x0005DBF0U;
    const std::uint32_t probe1 = 0x0005DBF4U;
    std::uint32_t headerEntry = 0;
    std::uint32_t rdram0 = 0, rdram1 = 0;
    std::uint32_t rom0 = 0, rom1 = 0;
    std::uint32_t romOffset0 = 0xFFFFFFFFU, romOffset1 = 0xFFFFFFFFU;
    std::uint32_t physicalEntry = 0xFFFFFFFFU;
    std::uint32_t payloadSize = 0;
    if (machine->bus().read32(m64plus::n64::Bus::kCartridgeBase + 8U, headerEntry) &&
        headerEntry >= 0x80000000U && headerEntry < 0xC0000000U) {
        physicalEntry = headerEntry & 0x1FFFFFFFU;
        const std::size_t available = machine->bus().cartridgeSize() > 0x1000U
                ? machine->bus().cartridgeSize() - 0x1000U : 0U;
        payloadSize = static_cast<std::uint32_t>(
                std::min<std::size_t>(available, 0x100000U));
        if (probe0 >= physicalEntry) {
            const std::uint64_t offset = 0x1000ULL +
                    static_cast<std::uint64_t>(probe0 - physicalEntry);
            if (offset + 4ULL <= machine->bus().cartridgeSize() &&
                offset - 0x1000ULL + 4ULL <= payloadSize) {
                romOffset0 = static_cast<std::uint32_t>(offset);
                machine->bus().read32(m64plus::n64::Bus::kCartridgeBase + romOffset0, rom0);
            }
        }
        if (probe1 >= physicalEntry) {
            const std::uint64_t offset = 0x1000ULL +
                    static_cast<std::uint64_t>(probe1 - physicalEntry);
            if (offset + 4ULL <= machine->bus().cartridgeSize() &&
                offset - 0x1000ULL + 4ULL <= payloadSize) {
                romOffset1 = static_cast<std::uint32_t>(offset);
                machine->bus().read32(m64plus::n64::Bus::kCartridgeBase + romOffset1, rom1);
            }
        }
    }
    machine->bus().rdram().read32(probe0, rdram0);
    machine->bus().rdram().read32(probe1, rdram1);
    // Inspect the pointer used by the guest refill handler and nearby PTEs.
    std::uint32_t pageTablePointer = 0;
    machine->bus().rdram().read32(0x0005E4A4U, pageTablePointer);
    constexpr std::uint32_t kNeighborPteAddresses[9] = {
        0x0005DBE8U, 0x0005DBECU, 0x0005DBF8U,
        0x0005DBFCU, 0x0005DC00U, 0x0005DC04U,
        0x0005DC08U, 0x0005DC0CU, 0x0005DC10U
    };
    const jsize probeBase = kDiagnosticValues;
    values[probeBase] = static_cast<jlong>(headerEntry);
    values[probeBase + 1] = static_cast<jlong>(physicalEntry);
    values[probeBase + 2] = static_cast<jlong>(payloadSize);
    values[probeBase + 3] = static_cast<jlong>(romOffset0);
    values[probeBase + 4] = static_cast<jlong>(rdram0);
    values[probeBase + 5] = static_cast<jlong>(rom0);
    values[probeBase + 6] = static_cast<jlong>(romOffset1);
    values[probeBase + 7] = static_cast<jlong>(rdram1 ^ (static_cast<std::uint64_t>(rom1) << 32U));
    values[probeBase + 8] = static_cast<jlong>(pageTablePointer);
    for (std::size_t i = 0; i < 9U; ++i) {
        std::uint32_t word = 0;
        machine->bus().rdram().read32(kNeighborPteAddresses[i], word);
        values[probeBase + 9U + i] = static_cast<jlong>(word);
    }

    const jsize writeBase = probeBase + kBootMemoryProbeValues;
    const std::size_t writeCount = m64plus::n64::MipsCpu::kMemoryWriteHistoryCount;
    values[writeBase] = static_cast<jlong>(writeCount);
    for (std::size_t i = 0; i < writeCount; ++i) {
        m64plus::n64::MemoryWriteSnapshot write{};
        if (!cpu.readMemoryWrite(i, write)) {
            values[writeBase] = static_cast<jlong>(i);
            break;
        }
        const std::size_t offset = static_cast<std::size_t>(writeBase + 1) +
                i * static_cast<std::size_t>(kMemoryWriteHistoryEntryValues);
        values[offset] = static_cast<jlong>(write.pc);
        values[offset + 1U] = static_cast<jlong>(write.instruction);
        values[offset + 2U] = static_cast<jlong>(write.virtualAddress);
        values[offset + 3U] = static_cast<jlong>(write.physicalAddress);
        values[offset + 4U] = static_cast<jlong>(write.observedWord);
        values[offset + 5U] = static_cast<jlong>(write.baseRegister);
        values[offset + 6U] = static_cast<jlong>(write.sourceRegister);
        values[offset + 7U] = static_cast<jlong>(write.baseValue);
        values[offset + 8U] = static_cast<jlong>(write.sourceValue);
        values[offset + 9U] = static_cast<jlong>(write.instructionContextCount);
        for (std::size_t k = 0; k < write.instructionContextCount; ++k) {
            for (std::size_t field = 0; field < 14U; ++field) {
                values[offset + 10U + k * 14U + field] =
                        static_cast<jlong>(write.instructionContext[k * 14U + field]);
            }
        }
    }

    values[kRefillHistoryOffset] = static_cast<jlong>(
            m64plus::n64::MipsCpu::kRefillTraceCount);
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kRefillTraceCount; ++i) {
        m64plus::n64::InstructionSnapshot instruction{};
        if (!cpu.readRefillInstruction(i, instruction)) {
            values[kRefillHistoryOffset] = static_cast<jlong>(i);
            break;
        }
        const std::size_t offset = static_cast<std::size_t>(kRefillHistoryOffset + 1) + i * 14U;
        values[offset] = static_cast<jlong>(instruction.pc);
        values[offset + 1U] = static_cast<jlong>(instruction.instruction);
        values[offset + 2U] = static_cast<jlong>(instruction.t0);
        values[offset + 3U] = static_cast<jlong>(instruction.t1);
        values[offset + 4U] = static_cast<jlong>(instruction.v0);
        values[offset + 5U] = static_cast<jlong>(instruction.v1);
        values[offset + 6U] = static_cast<jlong>(instruction.a0);
        values[offset + 7U] = static_cast<jlong>(instruction.k0);
        values[offset + 8U] = static_cast<jlong>(instruction.k1);
        values[offset + 9U] = static_cast<jlong>(instruction.t2);
        values[offset + 10U] = static_cast<jlong>(instruction.t8);
        values[offset + 11U] = static_cast<jlong>(instruction.sp);
        values[offset + 12U] = static_cast<jlong>(instruction.ra);
        values[offset + 13U] = static_cast<jlong>(instruction.a1);
    }
    values[kMemoryReadHistoryOffset] = static_cast<jlong>(
            m64plus::n64::MipsCpu::kMemoryReadHistoryCount);
    for (std::size_t i = 0; i < m64plus::n64::MipsCpu::kMemoryReadHistoryCount; ++i) {
        m64plus::n64::MemoryReadSnapshot read{};
        if (!cpu.readMemoryRead(i, read)) {
            values[kMemoryReadHistoryOffset] = static_cast<jlong>(i);
            break;
        }
        const std::size_t offset = static_cast<std::size_t>(kMemoryReadHistoryOffset + 1) + i * 8U;
        values[offset] = static_cast<jlong>(read.pc);
        values[offset + 1U] = static_cast<jlong>(read.instruction);
        values[offset + 2U] = static_cast<jlong>(read.virtualAddress);
        values[offset + 3U] = static_cast<jlong>(read.physicalAddress);
        values[offset + 4U] = static_cast<jlong>(read.baseRegister);
        values[offset + 5U] = static_cast<jlong>(read.baseValue);
        values[offset + 6U] = static_cast<jlong>(read.targetRegister);
        values[offset + 7U] = static_cast<jlong>(read.loadedValue);
    }
    const jsize totalValues = kMemoryReadHistoryOffset + kMemoryReadHistoryValues;
    jlongArray result = env->NewLongArray(totalValues);
    if (result != nullptr) {
        env->SetLongArrayRegion(result, 0, totalValues, values);
    }
    return result;
}


extern "C" JNIEXPORT jintArray JNICALL
Java_com_jsr_m64plus_MainActivity_nativeGetFramebufferSnapshot(
        JNIEnv* env, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return nullptr;

    // The RDP writes color data into RDRAM; the VI selects and scans out
    // the active display image. Read the VI registers rather than assuming
    // the RDP's most recently selected color image is the visible surface.
    std::uint32_t viStatus = 0;
    std::uint32_t viOrigin = 0;
    std::uint32_t viWidth = 0;
    auto& bus = machine->bus();
    if (!bus.read32(m64plus::n64::Bus::kViStatus, viStatus) ||
        !bus.read32(m64plus::n64::Bus::kViOrigin, viOrigin) ||
        !bus.read32(m64plus::n64::Bus::kViWidth, viWidth)) {
        return nullptr;
    }

    constexpr std::uint16_t kSnapshotHeight = 240U;
    std::vector<std::uint32_t> pixels;
    if (!m64plus::n64::RdpFramebuffer::copyViToArgb8888(
                bus.rdram(), viStatus, viOrigin, viWidth, kSnapshotHeight, pixels)) {
        return nullptr;
    }

    const std::size_t count = pixels.size() + 2U;
    if (count > static_cast<std::size_t>(std::numeric_limits<jsize>::max())) {
        return nullptr;
    }
    jintArray result = env->NewIntArray(static_cast<jsize>(count));
    if (result == nullptr) return nullptr;

    const jint dimensions[2] = {
        static_cast<jint>(viWidth),
        static_cast<jint>(kSnapshotHeight)
    };
    env->SetIntArrayRegion(result, 0, 2, dimensions);
    if (env->ExceptionCheck()) return nullptr;
    env->SetIntArrayRegion(result, 2, static_cast<jsize>(pixels.size()),
                           reinterpret_cast<const jint*>(pixels.data()));
    if (env->ExceptionCheck()) return nullptr;
    return result;
}


extern "C" JNIEXPORT jstring JNICALL
Java_com_jsr_m64plus_MainActivity_nativeGetFramebufferDiagnostic(
        JNIEnv* env, jclass, jlong handle) {
    auto* machine = reinterpret_cast<m64plus::n64::N64Machine*>(
            static_cast<std::uintptr_t>(handle));
    if (machine == nullptr) return env->NewStringUTF("framebuffer: máquina nula");

    constexpr std::uint16_t kSnapshotHeight = 240U;
    const auto& rdp = machine->rdp();
    const auto& image = rdp.colorImage;
    std::string reason = "snapshot válido";
    if (!rdp.hasColorImage) {
        reason = "RDP ainda não recebeu SET_COLOR_IMAGE";
    } else if (image.width == 0U) {
        reason = "largura da imagem é zero";
    } else if (image.width > m64plus::n64::RdpFramebuffer::kMaxWidth) {
        reason = "largura excede o limite do framebuffer";
    } else if (image.format != 0U) {
        reason = "formato não suportado pelo conversor (esperado RGBA)";
    } else if (image.size != 2U && image.size != 3U) {
        reason = "tamanho de pixel não suportado (esperado RGBA16/32)";
    } else {
        const std::uint64_t bytesPerPixel = image.size == 2U ? 2U : 4U;
        const std::uint64_t endAddress =
                static_cast<std::uint64_t>(image.address) +
                static_cast<std::uint64_t>(image.width) * kSnapshotHeight * bytesPerPixel;
        if (endAddress > machine->bus().rdram().size()) {
            reason = "intervalo do framebuffer ultrapassa a RDRAM";
        } else {
            std::vector<std::uint32_t> pixels;
            if (!m64plus::n64::RdpFramebuffer::copyToArgb8888(
                        machine->bus().rdram(), image, kSnapshotHeight, pixels)) {
                reason = "conversão do framebuffer falhou";
            }
        }
    }

    const std::string diagnostic =
            "RDP framebuffer: " + reason +
            " | format=" + std::to_string(image.format) +
            " size=" + std::to_string(image.size) +
            " width=" + std::to_string(image.width) +
            " height=240"
            " address=" + std::to_string(image.address) +
            " RDRAM=" + std::to_string(machine->bus().rdram().size());
    return env->NewStringUTF(diagnostic.c_str());
}
