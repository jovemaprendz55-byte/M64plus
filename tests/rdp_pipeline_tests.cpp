#include "n64_renderer/rdp_command_stream.h"
#include "n64_renderer/rdp_dma_reader.h"

#include <cassert>
#include <cstdint>
#include <vector>

using namespace n64vk::rdp;

namespace {
struct DecodeCapture {
    size_t calls = 0;
    size_t last_words = 0;
    uint8_t last_opcode = 0;
    bool keep_going = true;
};

bool capture(const CommandView& command, void* user) {
    auto& state = *static_cast<DecodeCapture*>(user);
    ++state.calls;
    state.last_words = command.word_count;
    state.last_opcode = command.opcode;
    return state.keep_going;
}

void test_command_decoder() {
    // One single-word RDP command followed by a two-word texture rectangle.
    const uint32_t stream[] = {
        0x00000000u, 0x00000000u,
        0x24000000u, 0x11111111u,
        0x22222222u, 0x33333333u
    };
    DecodeCapture capture_state;
    size_t consumed = 0;
    const auto status = decode_command_stream(
        stream, 6, capture, &capture_state, &consumed);
    assert(status == DecodeStatus::Complete);
    assert(capture_state.calls == 2);
    assert(capture_state.last_opcode == 0x24);
    assert(capture_state.last_words == 4);
    assert(consumed == 6);

    const uint32_t truncated[] = {0x08000000u, 0u, 0u, 0u};
    consumed = 99;
    assert(decode_command_stream(truncated, 4, capture, &capture_state,
                                 &consumed) == DecodeStatus::IncompleteCommand);
    assert(consumed == 0);

    const uint32_t triangle[8] = {0x08000000u};
    assert(command_word_count(0x08) == 8);
    assert(decode_command_stream(triangle, 8, capture, &capture_state,
                                 &consumed) == DecodeStatus::Complete);

    assert(decode_command_stream(nullptr, 1, capture, &capture_state,
                                 nullptr) == DecodeStatus::InvalidInput);
}

void test_dram_dma() {
    const uint32_t dram[] = {0, 1, 2, 3, 4, 5, 6, 7};
    uint32_t output[4] = {};
    const DmaMemoryView memory{dram, 8, nullptr, 0};
    const auto result = read_dma_commands(
        0x00000008u, 0x00000010u, false, memory, output, 2);
    assert(result.status == DmaReadStatus::Complete);
    assert(result.words_written == 2);
    assert(result.commands_read == 1);
    assert(output[0] == 2 && output[1] == 3);

    const auto out_of_range = read_dma_commands(
        0x00000020u, 0x00000028u, false, memory, output, 2);
    assert(out_of_range.status == DmaReadStatus::AddressOutOfRange);
}

void test_xbus_wrap() {
    std::vector<uint32_t> dmem(1024);
    for (size_t i = 0; i < dmem.size(); ++i)
        dmem[i] = static_cast<uint32_t>(i);

    uint32_t output[4] = {};
    const DmaMemoryView memory{nullptr, 0, dmem.data(), dmem.size()};
    const auto result = read_dma_commands(
        0x00000ff8u, 0x00001008u, true, memory, output, 4);
    assert(result.status == DmaReadStatus::Complete);
    assert(result.commands_read == 2);
    assert(output[0] == 1022 && output[1] == 1023);
    assert(output[2] == 0 && output[3] == 1);
}

void test_dma_rejections() {
    const uint32_t dram[2] = {0, 0};
    uint32_t output[2] = {};
    const DmaMemoryView memory{dram, 2, nullptr, 0};
    assert(read_dma_commands(0, 8, false, memory, output, 1).status ==
           DmaReadStatus::OutputTooSmall);
    // DPC register addresses are aligned by the hardware mask (low 3 bits ignored).
    assert(read_dma_commands(0, 7, false, memory, output, 2).status ==
           DmaReadStatus::Empty);
    assert(read_dma_commands(0, 8, false, memory, nullptr, 2).status ==
           DmaReadStatus::InvalidInput);
    assert(read_dma_commands(0, 8, true, memory, output, 2).status ==
           DmaReadStatus::InvalidInput);
}
} // namespace

int main() {
    test_command_decoder();\n    test_split_command_accumulation();
    test_dram_dma();
    test_xbus_wrap();
    test_dma_rejections();
    return 0;
}
