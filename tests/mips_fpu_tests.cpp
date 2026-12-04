#include "n64/bus.h"
#include "n64/cp0.h"
#include "n64/mips_cpu.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {
using m64plus::n64::Bus;
using m64plus::n64::Cp0;
using m64plus::n64::MipsCpu;

constexpr std::uint64_t kTestPc = 0xFFFFFFFF80000000ULL;

std::uint32_t mtc1(unsigned gpr, unsigned fpr) {
    return (0x11U << 26U) | (0x04U << 21U) |
           (gpr << 16U) | (fpr << 11U);
}

std::uint32_t fp(unsigned format, unsigned ft, unsigned fs,
                 unsigned fd, unsigned function) {
    return (0x11U << 26U) | (format << 21U) | (ft << 16U) |
           (fs << 11U) | (fd << 6U) | function;
}

bool run(Bus& bus, MipsCpu& cpu, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        if (!cpu.step(bus) || cpu.hasLastException()) return false;
    }
    return true;
}
}

int main() {
    Bus bus;
    MipsCpu cpu;

    // Enable COP1 and FR=1, then verify MTC1 + ADD.S bit-exactly.
    if (!bus.write32(0x00U, mtc1(1U, 1U)) ||
        !bus.write32(0x04U, mtc1(2U, 2U)) ||
        !bus.write32(0x08U, fp(0x10U, 2U, 1U, 3U, 0x00U))) {
        std::cerr << "FAIL: could not write single-precision test program\n";
        return EXIT_FAILURE;
    }
    cpu.reset(kTestPc);
    if (!cpu.setCp0Register(Cp0::kStatus, Cp0::kStatusCu1 | Cp0::kStatusFr)) {
        std::cerr << "FAIL: could not enable COP1/FR\n";
        return EXIT_FAILURE;
    }
    cpu.setRegister(1U, 0x3F800000U); // 1.0f
    cpu.setRegister(2U, 0x40000000U); // 2.0f
    if (!run(bus, cpu, 3U) ||
        static_cast<std::uint32_t>(cpu.fpr(3U)) != 0x40400000U) {
        std::cerr << "FAIL: ADD.S did not produce exact 3.0f\n";
        return EXIT_FAILURE;
    }

    // FR=0 stores each double across an even/odd FPR pair.
    if (!bus.write32(0x00U, mtc1(1U, 0U)) ||
        !bus.write32(0x04U, mtc1(2U, 1U)) ||
        !bus.write32(0x08U, mtc1(3U, 2U)) ||
        !bus.write32(0x0CU, mtc1(4U, 3U)) ||
        !bus.write32(0x10U, fp(0x11U, 2U, 0U, 4U, 0x00U))) {
        std::cerr << "FAIL: could not write paired-double test program\n";
        return EXIT_FAILURE;
    }
    cpu.reset(kTestPc);
    if (!cpu.setCp0Register(Cp0::kStatus, Cp0::kStatusCu1)) {
        std::cerr << "FAIL: could not enable COP1/FR=0\n";
        return EXIT_FAILURE;
    }
    cpu.setRegister(1U, 0x3FF80000U); // high word of 1.5
    cpu.setRegister(2U, 0x00000000U); // low word of 1.5
    cpu.setRegister(3U, 0x40020000U); // high word of 2.25
    cpu.setRegister(4U, 0x00000000U); // low word of 2.25
    if (!run(bus, cpu, 5U) ||
        static_cast<std::uint32_t>(cpu.fpr(4U)) != 0x400E0000U ||
        static_cast<std::uint32_t>(cpu.fpr(5U)) != 0x00000000U) {
        std::cerr << "FAIL: FR=0 ADD.D did not preserve paired FPR semantics\n";
        return EXIT_FAILURE;
    }

    std::cout << "MIPS COP1 single and paired-double tests passed.\n";
    return EXIT_SUCCESS;
}
