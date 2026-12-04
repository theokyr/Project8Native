#include "native_renderer/title_output_identity.h"
#include <initializer_list>
#include <iostream>
#include <sstream>
using namespace thps::native_renderer;

namespace {
constexpr std::string_view run="0123456789abcdef0123456789abcdef";
constexpr std::string_view foreign_run="fedcba9876543210fedcba9876543210";
TitleOutputSwap row(uint64_t serial,uint64_t boundary,uint64_t cohort,uint64_t order,
                    std::string_view id=run) {
    return {serial,boundary,cohort,order,std::string(id)};
}
TitleOutputIdentity bound() {
    TitleOutputIdentity result;result.bind_run(run);return result;
}
}

int main() {
    unsigned checks=0,failures=0;
    const auto check=[&](bool value,const char* message) {
        ++checks;if(!value){++failures;std::cerr<<message<<'\n';}
    };
    const auto rejects=[&](auto operation,const char* message) {
        bool rejected=false;try {operation();}catch(const Error&) {rejected=true;}
        check(rejected,message);
    };
    TitleOutputIdentity join;
    check(!join.closed(false,true,row(1,1,1,1)),"unselected interval has no alias");
    check(!join.closed(true,false,{}),"empty interval has no phantom alias");
    check(join.records()==0 && !join.capture_cohort(1),"ineligible intervals admit no capture");
    join.bind_run(run);
    const auto same=row(913,71,71,1683);
    check(join.closed(true,true,same)==same,"same-frame closure preserves exact supplied identities");
    check(!join.capture_cohort(913),"completed but unwritten row is not capture-selectable");
    join.written(same);
    check(join.capture_cohort(913)==71,"successfully written selected cohort is capture-selectable");
    check(!join.capture_cohort(0) && !join.capture_cohort(912) && !join.capture_cohort(914),
        "zero and adjacent serials cannot select by frame offsets");
    const auto prior=row(10007,910,304,1701);
    check(join.closed(true,true,prior)==prior,"prior cohort survives arbitrary serial/frame offsets");
    check(!join.capture_cohort(10007) && join.capture_cohort(913)==71,
        "only the last successfully written row is selectable while the next is pending");
    join.written(prior);
    check(join.capture_cohort(10007)==304 && !join.capture_cohort(913),
        "publication advances selection to the exact new serial only");
    check(join.records()==2,"only completed eligible cohorts are counted");
    std::ostringstream encoded;write_title_output_swap(encoded,prior);
    check(encoded.str()=="{\"schema\":1,\"identity_version\":1,\"run_id\":\"0123456789abcdef0123456789abcdef\",\"output_swap_serial\":10007,\"boundary_frame\":910,\"cohort_frame\":304,\"last_order\":1701}\n",
        "versioned row binds run and distinguishes boundary from completed cohort");
    rejects([&]{join.closed(true,true,row(10007,911,305,1));},"repeated swap serial rejected");
    check(join.failed() && !join.capture_cohort(10007),"rejection permanently closes selection");
    rejects([&]{join.closed(true,true,row(10008,912,306,1));},"new serial cannot hide an earlier contradiction");

    check(valid_title_output_run_id(run) && valid_title_output_run_id(std::string(32,'0')),
        "canonical lowercase hexadecimal run IDs accepted");
    for(const auto& bad:std::initializer_list<std::string>{"",std::string(31,'a'),std::string(33,'a'),
            "0123456789ABCDEF0123456789ABCDEF","0123456789abcdef0123456789abcdeg",
            "0123456789abcdef0123456789abcde-","0123456789abcdef0123456789abcde\n"}) {
        TitleOutputIdentity invalid;
        check(!valid_title_output_run_id(bad),"malformed run ID recognized");
        rejects([&]{invalid.bind_run(bad);},"missing/noncanonical run ID rejected");
        check(invalid.failed() && !invalid.capture_cohort(1),"bad run cannot admit a capture");
        rejects([&]{invalid.bind_run(run);},"invalid run cannot be repaired into a new lifetime");
        std::ostringstream out;
        rejects([&]{write_title_output_swap(out,row(1,2,1,1,bad));},"writer rejects unescaped foreign run syntax");
        check(out.str().empty(),"invalid run writes no partial JSON row");
    }
    TitleOutputIdentity unbound;
    rejects([&]{unbound.closed(true,true,row(1,2,1,1));},"selected row requires a bound run");
    for(const auto id:{run,foreign_run}) {
        auto rebinding=bound();rebinding.closed(true,true,same);rebinding.written(same);
        rejects([&]{rebinding.bind_run(id);},"same or foreign run cannot rebind a lifetime");
        check(!rebinding.capture_cohort(same.output_swap_serial),"rebinding poisons old capture selection");
    }
    auto foreign=bound();foreign.closed(true,true,same);foreign.written(same);
    rejects([&]{foreign.closed(true,true,row(10007,910,304,1701,foreign_run));},
        "canonical foreign-run row rejected");
    check(foreign.records()==1 && !foreign.capture_cohort(913),"foreign row is not admitted or recoverable");

    for(const auto bad:{row(0,2,1,1),row(1,0,1,1),row(1,2,0,1),row(1,2,1,0),row(1,2,1,4097)}) {
        auto invalid=bound();
        rejects([&]{invalid.closed(true,true,bad);},"missing serial/boundary/cohort/order or oversized order rejected");
        check(invalid.failed() && invalid.records()==0,"invalid candidate creates no admitted alias");
    }
    for(const auto next:{row(1,400,200,1),row(3,400,100,1),row(3,400,99,1)}) {
        auto contradiction=bound();contradiction.closed(true,true,row(2,300,100,1));
        rejects([&]{contradiction.closed(true,true,next);},"regressing serial or reused/regressing cohort rejected");
    }
    auto stopped=bound();const auto stopped_row=row(4,8,7,2);
    stopped.closed(true,true,stopped_row);stopped.written(stopped_row);stopped.stop();
    check(!stopped.capture_cohort(4),"stopped lifetime cannot select its last written row");
    check(!stopped.closed(false,true,{}),"unselected shutdown callbacks remain inert");
    rejects([&]{stopped.closed(true,true,row(5,9,8,2));},"stopped lifetime cannot be silently rearmed");
    auto io_failure=bound();io_failure.closed(true,true,same);
    std::ostringstream failed_out;failed_out.setstate(std::ios::badbit);
    write_title_output_swap(failed_out,same);failed_out.flush();
    check(!failed_out && !io_failure.capture_cohort(913),"failed writer never publishes a selectable alias");
    io_failure.invalidate();
    rejects([&]{io_failure.written(same);},"writer failure cannot later acknowledge its partial row");
    rejects([&]{io_failure.closed(true,true,row(10007,910,304,1));},"writer failure cannot resume admission");
    for(bool duplicate:{false,true}) {
        auto invalid_ack=bound();invalid_ack.closed(true,true,same);
        if(duplicate)invalid_ack.written(same);
        rejects([&]{invalid_ack.written(duplicate?same:prior);},"duplicate or unmatched write acknowledgement rejected");
        check(!invalid_ack.capture_cohort(913),"bad write acknowledgement cannot leave a usable alias");
    }
    auto bounded=bound();
    for(uint64_t i=1;i<=TitleOutputIdentity::kMaximumRecords;++i)
        bounded.closed(true,true,row(i*3,i+100,i,4096));
    check(bounded.records()==TitleOutputIdentity::kMaximumRecords,"record budget includes every accepted row");
    rejects([&]{bounded.closed(true,true,row(20000,20000,20000,1));},"bounded ledger refuses growth beyond its reservation");
    std::cout<<"title output identity checks="<<checks<<" failures="<<failures<<'\n';
    return failures?1:0;
}
