#include "n64/cp0.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

int main() {
    using m64plus::n64::Cp0;
    Cp0 cp0;
    constexpr std::uint64_t written = 0xFFFFFFFFA5C3F07FULL;
    if (!cp0.write(Cp0::kTagLo, written)) {
        std::cerr << "FAIL: MTC0 TagLo write was rejected\\n";
        return EXIT_FAILURE;
    }
    if (cp0.read(Cp0::kTagLo) != 0xA5C3F07FULL) {
        std::cerr << "FAIL: TagLo did not retain its 32-bit value\\n";
        return EXIT_FAILURE;
    }
    if (!cp0.write(Cp0::kTagHi, written) ||
        cp0.read(Cp0::kTagHi) != 0xA5C3F07FULL) {
        std::cerr << "FAIL: TagHi MTC0 write/read failed\\n";
        return EXIT_FAILURE;
    }
    cp0.reset();
    if (cp0.read(Cp0::kTagLo) != 0U || cp0.read(Cp0::kTagHi) != 0U) {
        std::cerr << "FAIL: Tag register reset value is not zero\\n";
        return EXIT_FAILURE;
    }
    std::cout << "PASS: TagLo/TagHi MTC0 write/read and reset\\n";
    return EXIT_SUCCESS;
}
