#include "n64/bus.h"
#include "n64/mips_cpu.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

int main() {
    using m64plus::n64::Bus;
    using m64plus::n64::MipsCpu;

    Bus bus;
    MipsCpu cpu;
    constexpr std::uint64_t loopPc = 0xFFFFFFFF80000000ULL;

    // BEQ $zero,$zero,-1: branch to its own address.
    // The following NOP is the architectural branch delay slot.
    if (!bus.write32(0x000U, 0x1000FFFFU) ||
        !bus.write32(0x004U, 0x00000000U) ||
        !bus.write32(0x008U, 0x24090001U)) {
        std::cerr << "FAIL: could not write self-branch test program\n";
        return EXIT_FAILURE;
    }

    cpu.reset(loopPc);
    for (unsigned iteration = 0; iteration < 4U; ++iteration) {
        if (!cpu.step(bus) || cpu.hasLastException() ||
            cpu.pc() != loopPc + 4U) {
            std::cerr << "FAIL: BEQ did not schedule its delay slot on iteration "
                      << iteration << "\n";
            return EXIT_FAILURE;
        }
        if (!cpu.step(bus) || cpu.hasLastException() ||
            cpu.pc() != loopPc) {
            std::cerr << "FAIL: NOP delay slot did not return execution to the "
                         "self-branch on iteration "
                      << iteration << "\n";
            return EXIT_FAILURE;
        }
    }

    if (cpu.instructionsExecuted() != 8U || cpu.reg(9U) != 0U) {
        std::cerr << "FAIL: self-branch loop retired unexpected instructions "
                     "or escaped to the sentinel\n";
        return EXIT_FAILURE;
    }

    // A first-level TLB miss must preserve the CP0 fault registers before
    // the guest refill handler has a chance to overwrite them.
    cpu.reset(0x000000007F000BD0ULL);
    cpu.setTlbEnabled(true);
    if (!cpu.step(bus) || !cpu.hasFirstNonInterruptException() ||
        cpu.firstFaultCode() != 2U ||
        cpu.firstFaultBadVAddr() != 0x000000007F000BD0ULL ||
        cpu.firstFaultEntryHi() != 0x000000007F000000ULL ||
        cpu.firstFaultContext() == 0ULL) {
        std::cerr << "FAIL: first TLB miss did not preserve its CP0 fault snapshot\\n";
        return EXIT_FAILURE;
    }

    std::cout << "MIPS BEQ self-branch and delay-slot test passed.\n";
    return EXIT_SUCCESS;
}
