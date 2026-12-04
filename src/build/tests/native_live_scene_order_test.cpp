#include "native_renderer/live_title_renderer.h"
#include "native_renderer/title_graph_completion.h"

#include <iostream>

using namespace thps::native_renderer;
using Abi = DrawPacket::Abi;

namespace {
DrawPacket packet(Abi abi, std::uint64_t order) {
    DrawPacket result;
    result.abi = abi;
    result.frame_id = 1050;
    result.draw_id = order;
    result.indices = {0, 1, 2};
    return result;
}
}

int main() {
    int failures = 0;
    auto check = [&](const std::vector<DrawPacket>& packets, bool accepted,const char* label="existing case") {
        try {
            const auto triangles = validate_live_scene_packet_order(packets);
            if (!accepted || triangles != packets.size()) {++failures;std::cerr<<label<<": unexpected acceptance/count\n";}
        } catch (const Error& error) {
            if (accepted || error.code != ErrorCode::invalid_input) {++failures;std::cerr<<label<<": "<<error.what()<<'\n';}
        }
    };
    // V954: a world material at order 102 precedes the color anchor at 115.
    const std::vector<DrawPacket> captured_order = {
        packet(Abi::scene_depth_v1, 37),
        packet(Abi::scene_material_v1, 102),
        packet(Abi::scene_color_v1, 115),
        packet(Abi::scene_textured_v1, 116),
        packet(Abi::scene_material_v1, 117),
        packet(Abi::scene_textured_v1, 1580),
        packet(Abi::scene_atmosphere_v1, 1581),
    };
    check(captured_order, true);
    auto prelude=packet(Abi::scene_color_v1,100);
    prelude.vertex_shader.source_hash=0x0F30F0B79B26A1D5ull;prelude.pixel_shader.source_hash=0x2083547B9A88B49Cull;
    auto main_prelude=captured_order;main_prelude.insert(main_prelude.begin()+1,prelude);
    check(main_prelude,true,"source-qualified color prelude preserves the later world and sky boundary");
    main_prelude[1].pixel_shader.source_hash^=1;check(main_prelude,false,"unknown color prelude cannot change phase interpretation");
    main_prelude=captured_order;prelude.draw_id=1582;main_prelude.push_back(prelude);
    check(main_prelude,false,"color prelude cannot appear after the atmosphere phase");
    auto classic = captured_order;
    classic.erase(classic.begin() + 1);
    check(classic, true);
    auto material_leading = captured_order;
    material_leading.erase(material_leading.begin() + 2,
                           material_leading.begin() + 4);
    check(material_leading, true);
    auto mixed_lead = captured_order;
    mixed_lead.insert(mixed_lead.begin() + 2, packet(Abi::scene_depth_v1, 110));
    check(mixed_lead, true);

    // Changing-frame V1086: multiple DE49 world draws separate the color
    // anchor from the first material. They are not repeated sky draws.
    const auto world=[](uint64_t order) {
        auto p=packet(Abi::scene_textured_v1,order);p.stride=28;p.pixel_constants.resize(1);
        p.vertex_shader.source_hash=0xDE49B6743186CEB8ull;
        p.pixel_shader.source_hash=0x15941A9C1062510Full;return p;
    };
    // The same qualified world family also writes before the legacy anchor.
    auto early_world=captured_order;
    for(uint64_t order=103;order<=114;++order)
        early_world.insert(early_world.begin()+2+(order-103),world(order));
    check(early_world,true,"all twelve pre-anchor world draws retain their order");
    auto bad_early=early_world;bad_early[2].pixel_shader.source_hash^=1;
    check(bad_early,false,"unknown pre-anchor textured family remains rejected");
    bad_early=early_world;bad_early[2].stride=24;
    check(bad_early,false,"pre-anchor world layout must remain qualified");
    bad_early=early_world;bad_early[2].pixel_constants.clear();
    check(bad_early,false,"pre-anchor world constants remain required");
    std::vector<DrawPacket> world_lead={packet(Abi::scene_depth_v1,37),packet(Abi::scene_color_v1,114),
        world(123),world(126),world(127),packet(Abi::scene_material_v1,129),
        packet(Abi::scene_textured_v1,900),packet(Abi::scene_atmosphere_v1,901)};
    check(world_lead,true,"multiple world draws before material");
    auto unknown=world_lead;unknown[3].pixel_shader.source_hash=1;check(unknown,false,"unknown intervening shader");
    unknown=world_lead;unknown[3].stride=24;check(unknown,false,"wrong world stride");
    unknown=world_lead;unknown[3].pixel_constants.clear();check(unknown,false,"missing world constant");
    unknown=world_lead;unknown.push_back(world(902));check(unknown,true,"qualified world draw may follow atmosphere in the complete stream");
    unknown=world_lead;unknown[3].draw_id=123;check(unknown,false,"duplicate world order");

    auto wrong = captured_order;
    wrong[1].frame_id++;
    check(wrong, false);
    wrong = captured_order;
    wrong[1].draw_id = wrong[0].draw_id;
    check(wrong, false);
    wrong = captured_order;
    wrong[1].abi = Abi::scene_textured_v1;
    check(wrong, false);
    wrong = captured_order;
    wrong.push_back(packet(Abi::scene_material_v1, 1582));
    check(wrong, true,"material may follow atmosphere in the complete stream");
    check({}, false);
    check({packet(Abi::scene_depth_v1, 1)}, false);
    auto postfx=std::vector{packet(Abi::postfx_downsample_v1,1600)};
    auto ui=std::vector{packet(Abi::retail_ui_v1,1657)};
    const auto phases=[&](bool accepted) {
        try {validate_live_title_phase_order(captured_order,postfx,ui);
            if(!accepted) ++failures;
        } catch(const Error&) {if(accepted) ++failures;}
    };
    phases(true);
    ui[0].frame_id++;phases(false);ui[0].frame_id--;
    ui[0].draw_id=1599;phases(false);ui[0].draw_id=1657;
    postfx[0].frame_id++;phases(false);postfx[0].frame_id--;
    postfx[0].draw_id=1581;phases(false);

    // V1004 has a fully completed graph with 21 submissions; a count alone
    // must neither reject it nor certify a partial/stale final target.
    const TitleGraphCompletion complete{2000,26,830,831,21};
    if(!complete.matches(2000,831,831,21,1040,584)) ++failures;
    if(TitleGraphCompletion{}.matches(2000,831,831,20,1040,584) ||
       complete.matches(2001,831,831,21,1040,584) ||
       complete.matches(2000,831,831,22,1040,584) ||
       complete.matches(2000,830,830,21,1040,584) ||
       complete.matches(2000,831,831,21,1024,1024)) ++failures;
    const TitleGraphCompletion early_ui{7,12,150,151,18};
    const TitleGraphCompletion direct_postfx{2000,26,830,830,21,true};
    if(!direct_postfx.matches(2000,830,830,21,1040,584) ||
       direct_postfx.matches(2000,831,831,21,1040,584))++failures;
    if(!early_ui.matches(7,151,151,18,1040,584)) ++failures;
    std::cout << "native live scene order failures=" << failures << '\n';
    return failures ? 1 : 0;
}
