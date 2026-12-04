#include "native_renderer/execution_ledger.h"
#include <iostream>
using namespace thps::native_renderer;
static DrawPacket packet(uint64_t frame,uint64_t order) {
    DrawPacket p;p.frame_id=frame;p.draw_id=order;p.resource_generation=order;
    p.width=p.height=1;p.stride=28;p.vertices={1,2,3,4};p.indices={0,1,2};
    p.vertex_shader.spirv={1,2,3};p.pixel_shader.spirv={4,5,6};
    p.vertex_shader.source_words={0x12345678};
    p.initial_color={17,31,47,255};p.initial_depth={.5f};
    TexturePacket t;t.width=t.height=1;t.row_bytes=4;t.rgba={1,2,3,4};p.textures={t};return p;
}
int main() {
    unsigned cases=0,failed=0;
    const auto check=[&](bool ok,const char* name){++cases;if(!ok){++failed;std::cerr<<name<<'\n';}};
    const auto reject=[&](auto operation,const char* name){bool rejected=false;
        try{operation();}catch(const Error& e){rejected=e.code==ErrorCode::invalid_input;}
        check(rejected,name);};
    ExecutionLedger ledger;
    std::vector<DrawPacket> scene{packet(7,1)},postfx{packet(7,3)},ui{packet(7,5)};
    auto wrong=ui;wrong[0].draw_id=1;
    reject([&]{ledger.admit_title(scene,postfx,wrong);},"duplicate source order");
    check(!scene[0].execution_ticket,"failed admission preserved caller");
    const auto before=scene[0];ledger.admit_title(scene,postfx,ui);
    check(same_draw_packet(before,scene[0]) && scene[0].execution_ticket,"snapshot preserves initialization and inputs");
    reject([&]{ledger.manifest();},"admission is not completion");
    reject([&]{ledger.presented_submission(7);},"admission cannot reply presented");
    reject([&]{ledger.complete();},"completion requires a pending submission");
    const auto color=ledger.create_attachment(1,1,1,"color");
    reject([&]{ledger.read_attachment(color,7);},"allocation is not initialized");
    scene[0].vertices[0]^=1;
    reject([&]{ledger.prepare(scene,{}, {color},false);},"changed geometry cannot borrow an admission");scene[0].vertices[0]^=1;
    scene[0].pixel_shader.spirv.edit()[0]^=1;
    reject([&]{ledger.prepare(scene,{}, {color},false);},"changed shader cannot borrow an admission");scene[0].pixel_shader.spirv.edit()[0]^=1;
    scene[0].blend=true;
    reject([&]{ledger.prepare(scene,{}, {color},false);},"changed raster cannot borrow an admission");scene[0].blend=false;
    scene[0].textures[0].rgba[0]^=1;
    reject([&]{ledger.prepare(scene,{}, {color},false);},"changed texture cannot borrow an admission");scene[0].textures[0].rgba[0]^=1;
    auto repeated=scene;repeated.push_back(scene[0]);
    reject([&]{ledger.prepare(repeated,{}, {color},false);},"duplicate execution within one submission");
    ExecutionLedger foreign;
    reject([&]{foreign.prepare(scene,{}, {},false);},"foreign session lease");
    ledger.prepare(scene,{}, {color},false);
    reject([&]{ledger.read_attachment(color,7);},"recording does not publish attachment writes");
    reject([&]{ledger.retire();},"pending GPU work cannot retire");
    reject([&]{ledger.seal(7,1,5,6,1);},"pending work cannot seal");
    reject([&]{ledger.complete();},"prepared packets are not recorded commands");
    reject([&]{ledger.record_draw(postfx[0]);},"recording must follow prepared packet identity");
    ledger.record_draw(scene[0]);
    reject([&]{ledger.record_draw(scene[0]);},"recording an extra draw is rejected");
    ledger.complete();const auto source=ledger.read_attachment(color,7,3,0);
    check(source.version==1 && source.producer==1,"completed producer identity");
    reject([&]{ledger.read_attachment(color,8);},"wrong-frame attachment dependency");
    reject([&]{ledger.prepare(scene,{}, {color},false);},"already executed lease");
    reject([&]{ledger.seal(7,1,5,6,1);},"missing admitted packets cannot seal");
    const auto filtered=ledger.create_attachment(1,1,1,"color");
    auto stale=source;++stale.version;
    reject([&]{ledger.prepare(postfx,{stale},{filtered},false);},"changed dependency version");
    auto future=source;++future.producer;
    reject([&]{ledger.prepare(postfx,{future},{filtered},false);},"uncompleted dependency submission");
    reject([&]{ledger.prepare(postfx,{source},{color},false);},"sampled attachment feedback is rejected");
    ledger.prepare(postfx,{source},{filtered},false);ledger.record_draw(postfx[0]);ledger.complete();
    auto copy=postfx.front();copy.draw_id=4;
    reject([&]{ledger.prepare(std::span(&copy,1),{}, {},false);},"derived draw cannot reuse source lease");
    ledger.derive(copy,ExecutionRole::ui_copy);
    std::vector<DrawPacket> composed{copy,ui.front()};const auto ui_target=ledger.create_attachment(1,1,1,"color");
    ledger.prepare(composed,{ledger.read_attachment(filtered,7,4,0)},{ui_target},false);
    for(const auto& p:composed)ledger.record_draw(p);ledger.complete();
    auto gamma=postfx.front();gamma.draw_id=6;
    ledger.derive(gamma,ExecutionRole::presentation_gamma);const auto final=ledger.create_attachment(1,1,1,"color");
    ledger.prepare(std::span(&gamma,1),{ledger.read_attachment(ui_target,7,6,0)},{final},false);ledger.record_draw(gamma);ledger.complete();
    reject([&]{ledger.seal(7,1,5,6,3);},"wrong final completion");
    ledger.seal(7,1,5,6,4);
    reject([&]{ledger.presented_submission(7);},"sealed draws cannot reply presented before the blit fence");
    const auto manifest=ledger.manifest();
    check(manifest.find("\"vertex_source_words\":1")!=std::string::npos &&
          manifest.find("\"pixel_source_words\":0")!=std::string::npos &&
          manifest.find("\"pixel_source_fingerprint\":1469598103934665603")!=std::string::npos,
          "execution receipt distinguishes owned source from null stage");
    check(manifest.find("\"completed_submission\":4")!=std::string::npos &&
          manifest.find("\"presentation\":null")!=std::string::npos,"sealed drawing is not presentation");
    reject([&]{ledger.presented(color,7);},"presenting an older output cannot certify this frame");
    ledger.presented(final,7);
    check(ledger.presented_submission(7)==4,"typed reply uses the completed presentation submission");
    reject([&]{ledger.presented_submission(8);},"presentation reply cannot be relabelled");
    check(ledger.manifest().find("\"blit_fenced\":true")!=std::string::npos,"presentation source matches final output");
    auto unowned=packet(7,9);
    reject([&]{ledger.prepare(std::span(&unowned,1),{}, {},false);},"unadmitted draw cannot follow sealed frame");
    ledger.retire();
    reject([&]{ledger.presented_submission(7);},"retirement invalidates presentation reply");
    reject([&]{ledger.manifest();},"retirement invalidates completion evidence");
    reject([&]{ledger.read_attachment(final,7);},"retired attachment id");
    reject([&]{ledger.prepare(scene,{}, {},false);},"retired admission token");
    std::vector<DrawPacket> next_scene{packet(8,1)},next_postfx{packet(8,3)},next_ui{packet(8,5)};
    ledger.admit_title(next_scene,next_postfx,next_ui);
    next_scene[0].execution_ticket=scene[0].execution_ticket;
    reject([&]{ledger.prepare(next_scene,{}, {},false);},"previous epoch cannot authorize a new frame");
    check(ledger.create_attachment(1,1,1,"color")>final,"attachment ids are not recycled on retirement");
    {
        ExecutionLedger history;auto first=packet(20,1);const auto a=history.create_attachment(1,1,1,"color");
        history.prepare(std::span(&first,1),{}, {a},false);history.record_draw(first);history.complete();
        reject([&]{history.read_history(a,20,21,1,2);},"history must be explicitly retained");
        history.retire(a);
        reject([&]{history.read_attachment(a,21);},"history cannot masquerade as a current-frame output");
        reject([&]{history.read_history(a,19,20,1,2);},"history source frame must match");
        reject([&]{history.read_history(a,20,22,1,2);},"history cannot skip a frame");
        reject([&]{history.read_history(a,20,21,1,ExecutionLedger::color_load);},"history cannot become mutable target initialization");
        const auto inherited=history.read_history(a,20,21,1,2);
        check(inherited.frame==20 && inherited.version==1 && inherited.producer==1,"history preserves exact completed producer");
        auto second=packet(21,1);const auto b=history.create_attachment(1,1,1,"color");
        reject([&]{history.prepare(std::span(&second,1),{inherited},{a},false);},"history storage is immutable");
        auto forged=inherited;++forged.version;
        reject([&]{history.prepare(std::span(&second,1),{forged},{b},false);},"history version cannot be substituted");
        history.prepare(std::span(&second,1),{inherited},{b},false);history.record_draw(second);history.complete();
        history.retire(b);
        reject([&]{history.read_history(a,20,21,1,2);},"superseded history is retired");
        const auto next=history.read_history(b,21,22,1,2);
        check(next.producer==2 && next.frame==21,"new history keeps the actual completion sequence");
        reject([&]{history.retire(b);},"unconsumed history cannot be rolled forward without a new producer");
        history.retire();reject([&]{history.read_history(b,21,22,1,2);},"ordinary retirement drops history");
    }
    {
        // Two independently completed color sources feed ordered, overlapping
        // rectangle copies. The ledger certifies dependencies, not pixel results.
        ExecutionLedger copies;
        std::vector<DrawPacket> sources{packet(30,1)},effects{packet(30,3),packet(30,5)};
        for(auto* group:{&sources,&effects})for(auto& p:*group) {
            p.width=12;p.height=10;p.initial_color.clear();p.initial_depth.clear();
        }
        copies.admit_title(sources,effects,{});
        const auto a=copies.create_attachment(8,8,1,"color");
        const auto b=copies.create_attachment(8,8,1,"resolved_color");
        const auto depth=copies.create_attachment(8,8,1,"depth");
        const auto msaa=copies.create_attachment(8,8,2,"color");
        const auto destination=copies.create_attachment(12,10,1,"color");
        const auto resolved_destination=copies.create_attachment(12,10,1,"resolved_color");
        const auto msaa_destination=copies.create_attachment(12,10,2,"color");
        copies.prepare(sources,{}, {a,b,depth,msaa},false);
        copies.record_draw(sources.front());copies.complete();
        const auto old_a=copies.read_attachment(a,30,5,ExecutionLedger::color_load);
        copies.prepare(std::span(&effects[0],1),{}, {a},false);
        copies.record_draw(effects[0]);copies.complete();
        const auto current_a=copies.read_attachment(a,30,5,ExecutionLedger::color_load);
        const auto current_b=copies.read_attachment(b,30,5,ExecutionLedger::color_load);
        check(current_a.version==2 && current_a.producer==2 &&
              current_b.version==1 && current_b.producer==1,
              "copy sources retain distinct completed versions and producers");
        using Copy=ExecutionLedger::AttachmentCopy;
        const Copy first{current_a,destination,3,{1,2,5,6},{8,6}};
        const Copy second{current_b,destination,1,{0,0,2,3},{8,6}};
        const auto consumer=std::span(&effects[1],1);
        const auto invalid_copy=[&](Copy bad,const char* name) {
            reject([&]{copies.prepare(consumer,{current_a},{destination},false,{bad});},name);
        };
        reject([&]{copies.prepare(consumer,{}, {destination},false,{first});},
               "copy requires an explicit source read dependency");
        auto stale_copy=first;stale_copy.source=old_a;
        reject([&]{copies.prepare(consumer,{old_a},{destination},false,{stale_copy});},
               "completed later write invalidates both stale copy and stale read");
        auto bad=first;--bad.source.version;
        invalid_copy(bad,"copy cannot join a fresh read with an older source version");
        bad=first;--bad.source.producer;
        invalid_copy(bad,"copy cannot substitute its source producer");
        bad=first;bad.source.frame=29;
        invalid_copy(bad,"copy cannot borrow a source from another frame");
        bad=first;bad.source.binding=0;
        invalid_copy(bad,"sample dependency cannot authorize a color copy");
        bad=first;bad.source.draw=99;
        reject([&]{copies.prepare(consumer,{bad.source},{destination},false,{bad});},
               "copy consumer must be a draw in this submission");
        bad=first;bad.source_key=0;
        invalid_copy(bad,"copy requires a nonzero source graph key");
        bad=first;bad.source.attachment=UINT64_MAX;
        invalid_copy(bad,"copy source attachment must exist");
        bad=first;bad.destination=UINT64_MAX;
        invalid_copy(bad,"copy destination attachment must exist");
        bad=first;bad.destination=a;
        reject([&]{copies.prepare(consumer,{current_a},{a},false,{bad});},
               "copy cannot read and write the same attachment");
        reject([&]{copies.prepare(consumer,{current_a},{b},false,{first});},
               "copy destination must be declared as an output");
        bad=first;bad.source_rect={1,2,1,6};
        invalid_copy(bad,"copy rejects zero source width");
        bad=first;bad.source_rect={1,6,5,2};
        invalid_copy(bad,"copy rejects reversed source height");
        bad=first;bad.source_rect={1,2,9,6};
        invalid_copy(bad,"copy source width is bounded by its attachment");
        bad=first;bad.source_rect={1,2,5,9};
        invalid_copy(bad,"copy source height is bounded by its attachment");
        bad=first;bad.destination_xy={9,6};
        invalid_copy(bad,"copy width must fit after the destination origin");
        bad=first;bad.destination_xy={8,7};
        invalid_copy(bad,"copy height must fit after the destination origin");
        bad=first;bad.destination_xy={UINT32_MAX,6};
        invalid_copy(bad,"copy destination X cannot wrap extent arithmetic");
        bad=first;bad.destination_xy={8,UINT32_MAX};
        invalid_copy(bad,"copy destination Y cannot wrap extent arithmetic");
        for(const auto id:{depth,msaa}) {
            bad=first;bad.source=copies.read_attachment(id,30,5,ExecutionLedger::color_load);
            reject([&]{copies.prepare(consumer,{bad.source},{destination},false,{bad});},
                   id==depth?"depth cannot masquerade as a copy color source":
                             "multisample source requires an explicit resolve before copying");
        }
        for(const auto id:{resolved_destination,msaa_destination}) {
            bad=first;bad.destination=id;
            reject([&]{copies.prepare(consumer,{current_a},{id},false,{bad});},
                   id==resolved_destination?"resolved snapshot cannot be a mutable copy destination":
                                             "copy destination must be single sample");
        }
        check(!copies.initialized(destination,30) &&
              copies.read_attachment(a,30).version==2 && copies.read_attachment(b,30).version==1,
              "rejected copies publish no output or source version changes");
        // Reuse the same unconsumed admission after every failed prepare.
        copies.prepare(consumer,{current_a,current_b},{destination},false,{first,second});
        reject([&]{copies.read_attachment(destination,30);},"prepared copies are not completed writes");
        reject([&]{copies.complete();},"copy dependencies do not replace recording the consumer draw");
        copies.record_draw(effects[1]);copies.complete();
        const auto copied=copies.read_attachment(destination,30);
        check(copied.version==1 && copied.producer==3 && copied.frame==30,
              "valid retry commits all copies as one completed destination version");
        check(copies.read_attachment(a,30).version==2 && copies.read_attachment(b,30).version==1,
              "copy completion preserves its immutable source versions");
        copies.seal_postfx(30,1,5,3);
        const auto receipt=copies.manifest();
        const auto first_record="{\"source_key\":3,\"source_attachment\":"+std::to_string(a)+
            ",\"source_version\":2,\"source_producer\":2,\"draw\":5,\"destination_attachment\":"+
            std::to_string(destination)+",\"source_rect\":[1,2,5,6],\"destination_rect\":[8,6,12,10]}";
        const auto second_record="{\"source_key\":1,\"source_attachment\":"+std::to_string(b)+
            ",\"source_version\":1,\"source_producer\":1,\"draw\":5,\"destination_attachment\":"+
            std::to_string(destination)+",\"source_rect\":[0,0,2,3],\"destination_rect\":[8,6,10,9]}";
        check(receipt.find("\"color_copies\":["+first_record+","+second_record+"]")!=std::string::npos,
              "manifest preserves overlapping copy order, source joins and both exact rectangles");
    }
    std::cout<<"execution ledger cases="<<cases<<" failed="<<failed<<'\n';return failed?1:0;
}
