#include "rdp_dma_pipeline.h"

namespace n64vk { namespace rdp {

DmaCommandPipeline::DmaCommandPipeline(
    uint32_t* dma_scratch, size_t dma_capacity_words,
    uint32_t* pending_storage, size_t pending_capacity_words)
    : dma_scratch_(dma_scratch),
      dma_capacity_words_(dma_capacity_words),
      accumulator_(pending_storage, pending_capacity_words) {}

DmaPipelineResult DmaCommandPipeline::process(
    uint32_t dpc_current, uint32_t dpc_end, bool xbus_dma,
    const DmaMemoryView& memory,
    CommandCallback callback, void* user) {
    DmaPipelineResult result{
        DmaPipelineStatus::DmaError,
        DmaReadStatus::InvalidInput,
        DecodeStatus::InvalidInput,
        0,
        0
    };

    if (!dma_scratch_ || !callback)
        return result;

    const DmaReadResult dma = read_dma_commands(
        dpc_current, dpc_end, xbus_dma, memory,
        dma_scratch_, dma_capacity_words_);
    result.dma_status = dma.status;

    if (dma.status == DmaReadStatus::Empty) {
        result.status = DmaPipelineStatus::Empty;
        return result;
    }
    if (dma.status != DmaReadStatus::Complete)
        return result;

    result.words_read = dma.words_written;
    result.decode_status = accumulator_.append(
        dma_scratch_, dma.words_written, callback, user,
        &result.commands_emitted);
    result.status = result.decode_status == DecodeStatus::InvalidInput
        ? DmaPipelineStatus::DecodeError
        : DmaPipelineStatus::Processed;
    return result;
}

} } // namespace n64vk::rdp
