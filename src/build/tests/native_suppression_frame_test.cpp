#include "native_renderer/suppression_frame.h"
#include <cstdlib>
#include <iostream>
using namespace thps::native_renderer;
void check(bool value,const char* message) {
    if(!value){std::cerr<<message<<'\n';std::exit(1);}
}
int main() {
    check(!native_reference_output_requested(nullptr),"reference output is off when its flag is absent");
    check(native_reference_output_requested("1"),"reference output admits only its explicit enabled value");
    for(const auto* value:{"", "0", "true", "false", "01", "1 ", " 1", "2"}) {
        bool rejected=false;try{native_reference_output_requested(value);}
        catch(const Error&){rejected=true;}
        check(rejected,"ambiguous reference output flag rejected");
    }
    // V1050 rendered frame1050 through UI order1568; frame1052 suppressed
    // order26 despite different shaders and order103 without a rendered packet
    // at that order. Range overlap must never authorize another frame.
    const TakeoverMarker captured{26,1568,1050,false};
    for(auto order:{26u,103u,1568u}) {
        check(captured.contains(1050,order),"same-frame range membership is retained");
        check(!captured.contains(1051,order) && !captured.contains(1052,order),
              "V1050 stale marker must not suppress subsequent frames");
    }
    check(!captured.contains(1049,26),"a future marker does not own an earlier frame");
    check(!captured.contains(1050,25) && !captured.contains(1050,1569),"range bounds remain strict");
    auto unbound=captured;unbound.frame=0;
    check(!unbound.contains(1050,26) && !unbound.contains(0,26),"legacy markers cannot authorize suppression");

    FrameTakeoverState enabled{true,TakeoverMarker{26,100,1050,true}};
    check(enabled.allows_cpu(false,true,26,26,true),"requested CPU packet ownership suppresses");
    check(!enabled.allows_cpu(true,true,25,25,true),"CPU clear is never draw-owned");
    check(enabled.allows_marker(1050,25,true,false) && enabled.allows_marker(1050,26,false,true),
          "requested marker ownership suppresses its clear and draw");
    FrameTakeoverState disabled{false,enabled.marker};
    check(!disabled.allows_cpu(false,true,26,26,true) &&
          !disabled.allows_marker(1050,26,false,true),"disabled frame latch cannot suppress");
    auto clear_marker=captured;clear_marker.clear=true;
    check(clear_marker.contains(1050,25,true),"only the declared same-frame preceding clear is in range");
    check(!clear_marker.contains(1052,25,true) && !clear_marker.contains(1050,24,true) &&
          !captured.contains(1050,25,true),"clear ownership cannot escape frame, order or declaration");
    const TakeoverMarker marker{26,1800,1050,true};
    SuppressionFrame frame;frame.frame=1051;
    for(int i=0;i<29;++i)frame.record(SuppressionRole::scene,true);
    frame.finish(1700,marker,marker);
    check(!frame.covered(),"V1011 scene-only evidence cannot masquerade as UI through high orders");
    frame.record(SuppressionRole::postfx,true);frame.record(SuppressionRole::ui,true);
    check(frame.covered(),"actual scene/postfx/UI roles qualify independently of order188");
    auto missing=frame;missing.record(SuppressionRole::ui,false);
    check(!missing.covered(),"one unsuppressed owned UI draw invalidates the complete frame");
    SuppressionFrame exact;exact.frame=1050;exact.last_order=1700;
    exact.record(SuppressionRole::scene,true);exact.record(SuppressionRole::postfx,true);
    check(exact.covered_exact_frame(1050,false),"exact rendered frame accepts a verified scene/postfx path without UI");
    check(!exact.covered_exact_frame(1051,false),"exact-frame proof cannot transfer to another rendered frame");
    check(!exact.covered_exact_frame(1050,true),"a rendered UI path requires independently covered UI callbacks");
    exact.record(SuppressionRole::ui,true);
    check(exact.covered_exact_frame(1050,true),"exact rendered frame accepts independently covered UI callbacks");
    auto exact_missing=exact;exact_missing.record(SuppressionRole::scene,false);
    check(!exact_missing.covered_exact_frame(1050,true),"an unsuppressed exact-frame callback rejects coverage");
    // V2039 ordinary execution retained more scene packets than the narrower
    // suppression eligibility whitelist: 1367 scene packets, 393 eligible.
    SuppressionFrame reference;reference.frame=2244;reference.last_order=1700;
    reference.eligible={393,22,13,0};
    const std::array<std::uint64_t,3> packets{1367,22,13};
    check(reference.reference_exact_frame(2244,1700,packets),"ordinary reference accepts exact completed roles with no suppression");
    check(!reference.covered_exact_frame(2244,true),"ordinary reference cannot qualify as takeover coverage");
    check(!exact.reference_exact_frame(1050,1700,{1,1,1}),"takeover suppression cannot qualify as ordinary reference");
    check(!reference.reference_exact_frame(2245,1700,packets),"reference coverage cannot transfer to another frame");
    check(!reference.reference_exact_frame(2244,1699,packets),"reference coverage requires the completed close tail");
    for(unsigned role=0;role<4;++role) {
        auto wrong=reference;
        if(role==3)wrong.eligible[role]=1;
        wrong.suppressed[role]=1;
        check(!wrong.reference_exact_frame(2244,1700,packets),"any scene/postfx/UI/clear suppression rejects reference");
    }
    for(unsigned role=0;role<3;++role) {
        auto missing_role=reference;missing_role.eligible[role]=0;
        check(!missing_role.reference_exact_frame(2244,1700,packets),"missing reference role rejects coverage");
    }
    for(unsigned role=1;role<3;++role) {
        auto partial=reference;--partial.eligible[role];
        check(!partial.reference_exact_frame(2244,1700,packets),"partial postfx/UI reference ledger rejects coverage");
        partial=reference;++partial.eligible[role];
        check(!partial.reference_exact_frame(2244,1700,packets),"extra postfx/UI reference callbacks reject coverage");
    }
    check(!reference.reference_exact_frame(2244,1700,{392,22,13}),"reference scene eligibility cannot exceed its archived packets");
    auto invalid_reference=reference;invalid_reference.last_order=4097;
    check(!invalid_reference.reference_exact_frame(2244,4097,packets),"invalid reference frame cannot qualify");
    // A real native window may publish its marker while original draws remain
    // enabled; marker presence does not turn reference execution into takeover.
    reference.presented_frame=2243;reference.eligible[3]=1;
    check(reference.reference_exact_frame(2244,1700,packets),"unsuppressed marker-era clear preserves ordinary reference");
    auto late=frame;late.finish(1700,{},marker);
    check(!late.covered(),"a marker arriving mid-frame cannot certify the prefix");
    auto replaced=marker;replaced.frame++;
    late.finish(1700,marker,replaced);
    check(!late.covered(),"same range from a new presentation is a different marker");
    late=frame;late.frame=1050;
    check(!late.covered(),"proof must follow the presented frame");
    auto legacy=marker;legacy.frame=0;late.finish(1700,legacy,legacy);
    check(!late.covered(),"legacy marker without frame identity is not a coordinator proof");
    const auto line=format_suppression_frame(frame);
    auto decoded=parse_suppression_frame(line);
    check(decoded.covered() && decoded.eligible==frame.eligible,"counter codec round trip");
    bool rejected=false;
    try{parse_suppression_frame("THP8SUP1 1051 1050 10 1 2 1 1 1 1 0 0");}
    catch(const Error&){rejected=true;}
    check(rejected,"suppressed cannot exceed eligible");
    SuppressionFrameReader reader;std::stringstream stream(line.substr(0,line.size()-1));
    check(!reader.next(stream),"partial final line is not completed-frame evidence");
    stream.clear();stream.seekp(0,std::ios::end);stream<<'\n';
    const auto first=reader.next(stream);
    check(first && first->covered(),"partial read must not advance past the pending record");
    stream.clear();stream.seekp(0,std::ios::end);stream<<line;
    rejected=false;try{reader.next(stream);}catch(const Error&){rejected=true;}
    check(rejected,"duplicate completed frames cannot reuse proof");
    for(const auto& text:{"26 1800 1 1050", "26 1800 1"}) {
        std::istringstream in(text);check(read_takeover_marker(in).valid(),"new and legacy marker ranges load");
    }
    for(const auto& text:{"0 1800 1 1050", "26 4097 1 1050", "26 1800 2 1050", "26 1800 1 broken",
                         "26 1800 1 18446744073709551616", "26 1800 1 1050 extra"}) {
        std::istringstream in(text);check(!read_takeover_marker(in).valid(),"malformed marker rejected");
    }
    std::cout<<"native completed suppression checks pass\n";
}
