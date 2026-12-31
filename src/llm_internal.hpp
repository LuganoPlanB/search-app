#pragma once

#include <planb/llm.hpp>

struct planb_llm_cancel {
    std::stop_source source;
};

namespace planb::llm::detail {

inline ModelFile xlmr_model_file() {
    return {"sentencepiece.bpe.model", 5069051,
        "cfc8146abe2a0488e9e2a0c56de7952f7c11ab059eca145a0a727afce0db2865"};
}

template<class Operation>
planb_llm_status inference_status(Operation operation) noexcept {
    try {
        operation();
        return PLANB_LLM_OK;
    } catch (const InferenceError& error) {
        return error.status();
    } catch (const ModelError& error) {
        switch (error.code()) {
        case ModelErrorCode::cancelled: return PLANB_LLM_CANCELLED;
        case ModelErrorCode::invalid_manifest: return PLANB_LLM_INVALID_ARGUMENT;
        case ModelErrorCode::cache_miss: return PLANB_LLM_MODEL_MISSING;
        case ModelErrorCode::integrity: return PLANB_LLM_INTEGRITY_ERROR;
        default: return PLANB_LLM_RESOURCE_ERROR;
        }
    } catch (const std::bad_alloc&) {
        return PLANB_LLM_RESOURCE_ERROR;
    } catch (const std::filesystem::filesystem_error&) {
        return PLANB_LLM_RESOURCE_ERROR;
    } catch (...) {
        return PLANB_LLM_INFERENCE_ERROR;
    }
}

inline std::stop_token stop_token(const planb_llm_cancel* cancel) noexcept {
    return cancel ? cancel->source.get_token() : std::stop_token{};
}

inline bool valid_utf8_buffer(planb_llm_utf8 text) noexcept {
    return text.bytes <= PLANB_LLM_MAX_TEXT_BYTES && (text.bytes == 0 || text.data);
}

inline std::string_view utf8_view(planb_llm_utf8 text) noexcept {
    return text.bytes ? std::string_view(text.data, text.bytes) : std::string_view{};
}

} // namespace planb::llm::detail
