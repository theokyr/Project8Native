#pragma once
#include "renderer.h"
#include <cstdint>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>

namespace thps::native_renderer {
// A presentation callback's serial names one SDK swap. The completed draw
// cohort may differ from its boundary frame; neither value is inferred from
// the CPU present counter. CPU-return/packet-close verification happens later.
struct TitleOutputSwap {
    uint64_t output_swap_serial=0,boundary_frame=0,cohort_frame=0,last_order=0;
    std::string run_id;
    bool operator==(const TitleOutputSwap&) const = default;
};

inline bool valid_title_output_run_id(std::string_view id) noexcept {
    if(id.size()!=32)return false;
    for(const auto c:id)if(!((c>='0' && c<='9') || (c>='a' && c<='f')))return false;
    return true;
}

class TitleOutputIdentity {
public:
    static constexpr uint32_t kMaximumRecords=4096;

    void bind_run(std::string_view run_id) {
        if(stopped_ || failed_ || !run_id_.empty())reject("Native output identity cannot rebind its lifetime");
        if(!valid_title_output_run_id(run_id))reject("Native output identity requires a canonical run ID");
        run_id_=run_id;
    }
    const std::string& run_id() const noexcept {return run_id_;}

    std::optional<TitleOutputSwap> closed(bool selected,bool has_draws,TitleOutputSwap row) {
        // Empty or unselected intervals cannot invent an output/cohort alias.
        if(!selected || !has_draws)return {};
        if(stopped_ || failed_)reject("Native output identity lifetime is closed");
        if(run_id_.empty() || row.run_id!=run_id_)reject("Native output identity belongs to a different run");
        if(!row.output_swap_serial || !row.boundary_frame || !row.cohort_frame ||
           !row.last_order || row.last_order>4096)
            reject("Native output identity missing cohort or invalid bounds");
        if(row.output_swap_serial<=last_.output_swap_serial || row.cohort_frame<=last_.cohort_frame)
            reject("Native output identity repeated or contradictory swap/cohort");
        if(records_==kMaximumRecords)reject("Native output identity record budget exhausted");
        last_=row;++records_;return row;
    }
    // A completed cohort is not capture-selectable until its exact row has
    // been successfully written and flushed by the lifetime's ledger owner.
    void written(const TitleOutputSwap& row) {
        if(stopped_ || failed_ || !records_ || row!=last_ ||
           row.output_swap_serial==written_.output_swap_serial)
            reject("Native output identity write acknowledgement is stale or invalid");
        written_=row;
    }
    std::optional<uint64_t> capture_cohort(uint64_t output_swap_serial) const noexcept {
        if(stopped_ || failed_ || !output_swap_serial ||
           output_swap_serial!=written_.output_swap_serial)return {};
        return written_.cohort_frame;
    }
    // Deliberately no reset: a mark change cannot make old serials admissible.
    void stop() noexcept {stopped_=true;}
    void invalidate() noexcept {failed_=true;}
    bool failed() const noexcept {return failed_;}
    uint32_t records() const noexcept {return records_;}

private:
    [[noreturn]] void reject(const char* message) {
        failed_=true;throw Error(ErrorCode::invalid_input,message);
    }
    TitleOutputSwap last_{},written_{};
    std::string run_id_;
    uint32_t records_=0;
    bool stopped_=false,failed_=false;
};

inline void write_title_output_swap(std::ostream& out,const TitleOutputSwap& row) {
    if(!valid_title_output_run_id(row.run_id))
        throw Error(ErrorCode::invalid_input,"Native output ledger requires a canonical run ID");
    out<<"{\"schema\":1,\"identity_version\":1,\"run_id\":\""<<row.run_id
        <<"\",\"output_swap_serial\":"<<row.output_swap_serial
        <<",\"boundary_frame\":"<<row.boundary_frame<<",\"cohort_frame\":"<<row.cohort_frame
        <<",\"last_order\":"<<row.last_order<<"}\n";
}
}
