#pragma once

#include "rdp_command_stream.h"
#include "rdp_dma_reader.h"

namespace n64vk { namespace rdp {

enum class DmaPipelineStatus : uint8_t {
    Processed,
    Empty,
    DmaError,
    DecodeError,
};

struct DmaPipelineResult {
    DmaPipelineStatus status;
    DmaReadStatus dma_status;
    DecodeStatus decode_status;
    size_t words_read;
    size_t commands_emitted;
};

// Joins the real DPC DMA reader to the incremental RDP command accumulator.
// Caller owns both buffers; no allocation occurs while processing a batch.
class DmaCommandPipeline {
public:
    DmaCommandPipeline(
        uint32_t* dma_scratch, size_t dma_capacity_words,
        uint32_t* pending_storage, size_t pending_capacity_words);

    DmaPipelineResult process(
        uint32_t dpc_current, uint32_t dpc_end, bool xbus_dma,
        const DmaMemoryView& memory,
        CommandCallback callback, void* user);

    size_t pending_words() const { return accumulator_.pending_words(); }
    void reset() { accumulator_.reset(); }

private:
    uint32_t* dma_scratch_;
    size_t dma_capacity_words_;
    CommandStreamAccumulator accumulator_;
};

} } // namespace n64vk::rdp
