#include "native_renderer/title_scene_shaders.h"
#include "native_renderer/renderer.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <fstream>
#include <iostream>
#include <string_view>
#include <tuple>
using namespace thps::native_renderer;
int main(int argc,char** argv) {
    if(argc==4 && std::string_view(argv[1])=="--validate-inventory") {
        try {
            TitleSceneShaderLibrary library(argv[2],argv[3]);
            std::cout<<"scene shader inventory recipes="<<title_scene_shader_recipes().size()<<" valid=true\n";
            return 0;
        } catch(const std::exception& e) {
            std::cerr<<"scene shader inventory invalid: "<<e.what()<<'\n';
            return 1;
        }
    }
    if(argc!=1) {std::cerr<<"usage: native_title_scene_shaders_test [--validate-inventory sources artifacts]\n";return 2;}
    unsigned cases=0,failures=0;
    const auto check=[&](bool ok,const char* label){++cases;if(!ok){++failures;std::cerr<<label<<'\n';}};
    const auto known=title_scene_shader_recipes();
    const auto depth_fragment_for=[&](uint64_t vertex,uint64_t pixel){
        const auto recipe=std::find_if(known.begin(),known.end(),[&](const auto& candidate){
            return candidate.vertex_hash==vertex && candidate.pixel_hash==pixel;});
        return recipe==known.end()?std::string_view{}:std::string_view(recipe->pixel_file);
    };
    check(depth_fragment_for(0xA302D8E66E30062Cull,0xA182991C9EEE2B83ull)==
          "scene_depth_alpha_a182_swapped.frag.spv" &&
          depth_fragment_for(0x96F25390C28C87E3ull,0xA182991C9EEE2B83ull)==
          "scene_depth_alpha_a182_swapped.frag.spv" &&
          depth_fragment_for(0x7AA3E7438F0570A9ull,0x93AA152E704C802Aull)==
          "scene_depth_alpha_7aa3_93aa.frag.spv" &&
          depth_fragment_for(0x7AA3E7438F0570A9ull,0xA182991C9EEE2B83ull)==
          "scene_depth_alpha.frag.spv" &&
          depth_fragment_for(0xA302D8E66E30062Cull,0x93AA152E704C802Aull)==
          "scene_depth_alpha.frag.spv" &&
          depth_fragment_for(0x96F25390C28C87E3ull,0x93AA152E704C802Aull)==
          "scene_depth_alpha.frag.spv",
          "guest alpha and reversed UV are limited to the observed depth pairs");
    const auto depth_only=[&](uint64_t vertex){
        const auto recipe=std::find_if(known.begin(),known.end(),[&](const auto& candidate){
            return candidate.vertex_hash==vertex && candidate.pixel_hash==0ull;});
        return recipe==known.end()?std::tuple<std::string_view,std::string_view,bool>{}
            :std::tuple<std::string_view,std::string_view,bool>{
                recipe->vertex_file,recipe->pixel_file,recipe->asset_mask==0};
    };
    check(depth_only(0xE460237BFBE6CB1Eull)==
          std::make_tuple(std::string_view("scene_depth.vert.spv"),
                          std::string_view("scene_depth.frag.spv"),true) &&
          depth_only(0xF99EFF58C4DBD265ull)==
          std::make_tuple(std::string_view("scene_depth.vert.spv"),
                          std::string_view("scene_depth.frag.spv"),true),
          "depth-only guest vertices reuse the null-pixel depth artifacts");
    // Generated coverage pair (tools/xenos_glsl_translate.py). The wide-material
    // A670 family binds nine asset textures.
    const auto generated=std::find_if(known.begin(),known.end(),[](const auto& candidate){
        return candidate.vertex_hash==0xA67094102B3B810Aull && candidate.pixel_hash==0xD67246C1D922C188ull;});
    check(generated!=known.end() &&
          std::string_view(generated->vertex_file)=="scene_material_a670.vert.spv" &&
          std::string_view(generated->pixel_file)=="scene_material_d672.frag.spv" &&
          generated->asset_mask==0x1ffu,
          "generated wide-material D672 recipe is registered");
    const auto five_layer=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x73FCB3D9A8812F27ull && recipe.pixel_hash==0x3F8DC5BC2BA7E98Eull;});
    check(five_layer!=known.end() && std::string_view(five_layer->vertex_file)=="scene_material_73fc.vert.spv" &&
          std::string_view(five_layer->pixel_file)=="scene_material_3f8d.frag.spv" && five_layer->asset_mask==0x7f,
          "observed 3F8D seven-texture pair has an exact source recipe");
    const auto normal_mapped=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x4A2FFBEDD50E200Dull && recipe.pixel_hash==0x1B6E79F1C32CC803ull;});
    check(normal_mapped!=known.end() && std::string_view(normal_mapped->vertex_file)=="scene_material_4a2.vert.spv" &&
          std::string_view(normal_mapped->pixel_file)=="scene_material_1b6e.frag.spv" && normal_mapped->asset_mask==0x7f,
          "observed 1B6E seven-texture pair has an exact source recipe");
    const auto distant=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x96B14AFDAFF78D48ull && recipe.pixel_hash==0x47A1169829F2BB5Aull;});
    check(distant!=known.end() && std::string_view(distant->vertex_file)=="scene_material_96b1.vert.spv" &&
          std::string_view(distant->pixel_file)=="scene_material_47a1.frag.spv" && distant->asset_mask==0x7,
          "observed 47A1 three-texture shadow pair has an exact source recipe");
    const auto dual_specular=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0xF32F76C4903921CAull && recipe.pixel_hash==0xC9661314B76C117Bull;});
    check(dual_specular!=known.end() && std::string_view(dual_specular->vertex_file)=="scene_material_f32f.vert.spv" &&
          std::string_view(dual_specular->pixel_file)=="scene_material_c966.frag.spv" && dual_specular->asset_mask==0x1f,
          "observed C966 five-texture dual-specular pair has an exact source recipe");
    const auto shadowed_dual=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x835D5FD9597702F5ull && recipe.pixel_hash==0xD5C9F298D804D1DAull;});
    check(shadowed_dual!=known.end() && std::string_view(shadowed_dual->vertex_file)=="scene_material_96b1.vert.spv" &&
          std::string_view(shadowed_dual->pixel_file)=="scene_material_d5c9.frag.spv" && shadowed_dual->asset_mask==0xf,
          "observed D5C9 four-texture dual-specular pair has an exact source recipe");
    const auto shadowed_ground=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0xD8A7C6C9422B5728ull && recipe.pixel_hash==0xD9F534C4C36B03E2ull;});
    check(shadowed_ground!=known.end() && std::string_view(shadowed_ground->vertex_file)=="ground.vert.spv" &&
          std::string_view(shadowed_ground->pixel_file)=="ground_dual_layer_shadow.frag.spv" && shadowed_ground->asset_mask==0x1ff,
          "observed D9F5 nine-texture shadow ground pair has an exact source recipe");
    const auto triple_ground=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x59529EEA22EB82BEull && recipe.pixel_hash==0xCA585AB18310A237ull;});
    check(triple_ground!=known.end() && std::string_view(triple_ground->vertex_file)=="ground.vert.spv" &&
          std::string_view(triple_ground->pixel_file)=="ground_dual_normal_shadow.frag.spv" && triple_ground->asset_mask==0x7ff,
          "observed CA58 eleven-texture shadow ground pair has an exact source recipe");
    const auto wide_triple=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x24A752FF1236C93Eull && recipe.pixel_hash==0x318B598C9CCBAA80ull;});
    check(wide_triple!=known.end() && std::string_view(wide_triple->vertex_file)=="scene_material_24a7.vert.spv" &&
          std::string_view(wide_triple->pixel_file)=="scene_material_318b.frag.spv" && wide_triple->asset_mask==0x7ff,
          "observed 318B eleven-texture wide material has an exact source recipe");
    for(const auto& expected:std::array{
            std::tuple{0x7B9070D31E2EA9D3ull,"scene_material_7b90.frag.spv",0x3ffu},
            std::tuple{0x4F433AAB7C9B297Dull,"scene_material_4f43.frag.spv",0x3fu}}) {
        const auto recipe=std::find_if(known.begin(),known.end(),[&](const auto& candidate){
            return candidate.vertex_hash==0x24A752FF1236C93Eull &&
                   candidate.pixel_hash==std::get<0>(expected);});
        check(recipe!=known.end() && std::string_view(recipe->pixel_file)==std::get<1>(expected) &&
              recipe->asset_mask==std::get<2>(expected),
              "observed hillside 2D material has an exact source recipe");
    }
    const auto cube_dual=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x24A752FF1236C93Eull && recipe.pixel_hash==0xEFA6F49617EB0165ull;});
    check(cube_dual!=known.end() && std::string_view(cube_dual->vertex_file)=="scene_material_24a7.vert.spv" &&
          std::string_view(cube_dual->pixel_file)=="scene_material_efa6.frag.spv" && cube_dual->asset_mask==0x7f,
          "observed EFA6 seven-texture cube material has an exact source recipe");
    const auto ee86=std::find_if(known.begin(),known.end(),[](const auto& recipe){
        return recipe.vertex_hash==0x7201670929BE650Bull && recipe.pixel_hash==0xEE8699C6656551C5ull;});
    check(ee86!=known.end() && std::string_view(ee86->vertex_file)=="scene_material_7201.vert.spv" &&
          std::string_view(ee86->pixel_file)=="scene_material_ee86.frag.spv" &&
          ee86->asset_mask==0x2007u && ee86->optional_asset_mask==0u,
          "observed EE86 four-fetch material has an exact source recipe");
    const auto reject=[&](auto fn,const char* label){bool caught=false;try{fn();}catch(const Error&){caught=true;}check(caught,label);};
    const auto& dd13=title_scene_shader_recipe(0x0C9C861F0B07F49Bull,0xDD13F86BD7D13E4Cull);
    const auto& d4f6=title_scene_shader_recipe(0x0C9C861F0B07F49Bull,0x0D4F6E005F24DA71ull);
    check(std::string_view(dd13.vertex_file)=="scene_material_0c9_gameplay.vert.spv",
        "DD13 live adapter requests the retail packed UV6/normal vertex layout");
    check(std::string_view(d4f6.vertex_file)=="scene_material_0c9_seven_uv.vert.spv",
        "DD13 correction does not change the separate seven-UV layout");
    reject([&]{title_scene_shader_recipe(dd13.vertex_hash,dd13.pixel_hash^1);},
        "adapter lookup rejects an unknown pixel source instead of falling back");
    reject([&]{title_scene_shader_recipe(dd13.vertex_hash^1,dd13.pixel_hash);},
        "adapter lookup rejects a mismatched vertex source");
    const auto root=std::filesystem::temp_directory_path()/("thp8-scene-shader-test-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if(!std::filesystem::create_directory(root))return 1;
    const auto save=[&](const char* name,const std::vector<uint32_t>& words) {
        std::ofstream out(root/name,std::ios::binary);
        for(auto word:words)for(unsigned i=0;i<4;++i)out.put(char(word>>(i*8)));
        if(!out)throw std::runtime_error("fixture write");
    };
    const std::vector<uint32_t> vs={0x12345678,0x11223344},ps={0xdeadbeef,7},alt={0xdeadbeef,8};
    const std::vector<uint32_t> code={0x07230203,0x10000,0,1,0}; // Authored header fixture, no GPU execution.
    save("0000000000000001.vert.source",vs);save("0000000000000002.frag.source",ps);
    save("0000000000000003.frag.source",alt);save("a.vert.spv",code);save("a.frag.spv",code);save("b.frag.spv",code);
    const TitleSceneShaderRecipe recipes[]={{1,2,"a.vert.spv","a.frag.spv",0x201f,0x18},{1,3,"a.vert.spv","b.frag.spv"},{1,0,"a.vert.spv","a.frag.spv"}};
    auto library=std::make_unique<TitleSceneShaderLibrary>(root,root,recipes);
    auto pair=library->select(vs,ps,4);
    check(pair && pair->vertex.source_words==vs && pair->pixel.source_words==ps,"complete source-selected pair");
    check(library->select(vs,alt,4)->pixel.source_hash==3,"tail word changes selection");
    check(pair && pair->asset_mask==0x201f && pair->optional_asset_mask==0x18,"CPU-selected pair owns its asset plan");
    auto changed=ps;changed.back()^=32;check(!library->select(vs,changed,4),"unknown tail does not fall back");
    auto prefix=vs;prefix.pop_back();check(!library->select(prefix,ps,4),"source prefix is not a match");
    check(!library->select(ps,vs,4),"stage identities cannot be swapped");
    check(!library->select(vs,{},4),"mode4 cannot borrow null pixel stage");
    auto depth=library->select(vs,{},5);
    check(depth && depth->pixel.source_hash==0 && depth->pixel.source_words.empty(),"explicit mode5 has no guest pixel source");
    reject([&]{library->select(vs,ps,5);},"mode5 cannot retain old pixel source");
    check(!library->select(vs,ps,0),"inactive mode has no recipe");
    reject([&]{library->select({},ps,4);},"missing vertex source rejects");
    reject([&]{library->select(std::vector<uint32_t>(16385),ps,4);},"source bound");
    check(consume_title_scene_shader(*pair,"a.vert.spv",1).source_words==vs,"consumer receives owned source");
    reject([&]{consume_title_scene_shader(*pair,"b.frag.spv",2);},"oracle-selected wrong filename rejects");
    reject([&]{consume_title_scene_shader(*pair,"a.frag.spv",3);},"oracle-selected wrong identity rejects");
    reject([&]{consume_title_scene_shader(*depth,"a.frag.spv",2);},"retained pixel hash cannot label null stage");
    const auto configured=root/"configured";
    std::filesystem::create_directory(configured);
    auto revised=code;revised[2]=0x1234; // Distinct authored generator word.
    save("configured/a.frag.spv",revised);
    TitleSceneShaderLibrary override_library(root,configured,recipes,root);
    const auto overridden=override_library.select(vs,ps,4);
    check(overridden && overridden->pixel.spirv==revised && overridden->vertex.spirv==code,
        "configured fragment wins while absent vertex falls back explicitly");
    check(overridden && overridden->pixel.source_words==ps && overridden->vertex.source_words==vs,
        "artifact overrides keep source-word provenance in its independent directory");
    check(override_library.select(vs,alt,4)->pixel.spirv==code,
        "partial configured package retains other recipes from fallback");
    TitleSceneShaderLibrary default_library(root,{},recipes,root);
    check(default_library.select(vs,ps,4)->pixel.spirv==code,
        "empty configured root preserves renderer-adjacent default");
    check(resolve_title_shader_artifact(configured,root,"a.frag.spv")==configured/"a.frag.spv" &&
          resolve_title_shader_artifact(configured,root,"a.vert.spv")==root/"a.vert.spv",
        "coordinator and scene library share explicit artifact precedence");
    reject([&]{resolve_title_shader_artifact(configured,{},"a.vert.spv");},
        "standalone resolution cannot invent a fallback root");
    reject([&]{resolve_title_shader_artifact(configured,root,"missing.frag.spv");},
        "missing shader in both roots rejects");
    reject([&]{resolve_title_shader_artifact(root/"missing",root,"a.frag.spv");},
        "nonempty invalid configured root cannot silently fall back");
    reject([&]{resolve_title_shader_artifact(configured,root,"../a.frag.spv");},
        "artifact resolver rejects parent traversal");
    reject([&]{resolve_title_shader_artifact(configured,root,"0000000000000002.frag.source");},
        "artifact resolver does not relocate guest source files");
    save("configured/a.frag.spv",{0,1,2,3,4});
    reject([&]{TitleSceneShaderLibrary bad(root,configured,recipes,root);},
        "present malformed override cannot borrow valid fallback shader");
    save("configured/a.frag.spv",{});
    reject([&]{TitleSceneShaderLibrary bad(root,configured,recipes,root);},
        "present empty override cannot borrow valid fallback shader");
    std::filesystem::remove(configured/"a.frag.spv");
    std::filesystem::create_directory(configured/"a.frag.spv");
    reject([&]{TitleSceneShaderLibrary bad(root,configured,recipes,root);},
        "present directory override cannot borrow valid fallback shader");
    std::filesystem::remove(configured/"a.frag.spv");
    std::error_code symlink_error;
    std::filesystem::create_symlink(configured/"missing.frag.spv",configured/"a.frag.spv",symlink_error);
    if(!symlink_error) {
        reject([&]{TitleSceneShaderLibrary bad(root,configured,recipes,root);},
            "dangling override cannot borrow valid fallback shader");
        std::filesystem::remove(configured/"a.frag.spv");
    }
    save("a.frag.spv",{0,1,2,3,4});save("0000000000000002.frag.source",alt);
    check(library->select(vs,ps,4)==pair && pair->pixel.spirv==code,"prepared inputs survive later file mutation");
    library.reset();check(pair->pixel.source_words==ps && depth->pixel.spirv==code,"shared immutable pair outlives library");
    reject([&]{TitleSceneShaderLibrary bad(root,root,recipes);},"corrupt SPIR-V rejects");
    save("a.frag.spv",code);save("0000000000000002.frag.source",ps);
    auto duplicate=recipes[0];const TitleSceneShaderRecipe duplicates[]={duplicate,duplicate};
    reject([&]{TitleSceneShaderLibrary bad(root,root,duplicates);},"duplicate pair rejects");
    save("0000000000000003.frag.source",ps);
    reject([&]{TitleSceneShaderLibrary bad(root,root,recipes);},"same source cannot have ambiguous recipes");
    save("0000000000000003.frag.source",alt);std::filesystem::remove(root/"0000000000000002.frag.source");
    reject([&]{TitleSceneShaderLibrary bad(root,root,recipes);},"missing source rejects before use");
    save("0000000000000002.frag.source",ps);
    const TitleSceneShaderRecipe traversal[]={{1,2,"../a.vert.spv","a.frag.spv"}};
    reject([&]{TitleSceneShaderLibrary bad(root,root,traversal);},"artifact path bound");
    check(title_shader_word_fingerprint({})==1469598103934665603ull,"empty source fingerprint");
    check(title_shader_word_fingerprint(vs)!=title_shader_word_fingerprint(ps),"fingerprint covers source content");
    auto missing_optional=recipes[0];missing_optional.asset_mask=0x2007;
    TitleSceneShaderLibrary partial(root,root,std::span(&missing_optional,1));
    check(partial.select(vs,ps,4)->optional_asset_mask==0x18,"absent shader slots retain optional fallback");
    auto bad_mask=recipes[0];bad_mask.asset_mask|=1u<<14;
    reject([&]{TitleSceneShaderLibrary bad(root,root,std::span(&bad_mask,1));},"native shadows cannot be CPU assets");
    bad_mask=recipes[0];bad_mask.optional_asset_mask|=0x4000;
    reject([&]{TitleSceneShaderLibrary bad(root,root,std::span(&bad_mask,1));},"optional slots cannot hide native shadow inputs");
    const std::array<uint32_t,6> unsigned_fetch={0x84000002,0x0e3a4071,0x001fe1ff,0x00a80d10,3,0xa00};
    check(scene_material_fetch0_mode(unsigned_fetch)==SceneMaterialFetch0Mode::unsigned_xy,
        "retail order-618 unsigned BC5 fetch0");
    auto signed_fetch=unsigned_fetch;signed_fetch[0]|=1u<<2;
    check(scene_material_fetch0_mode(signed_fetch)==SceneMaterialFetch0Mode::signed_null_x,
        "signed BC5 X retains null-view path");
    auto unsupported_fetch=unsigned_fetch;unsupported_fetch[0]|=2u<<2;
    reject([&]{scene_material_fetch0_mode(unsupported_fetch);},"biased fetch0 X rejects");
    unsupported_fetch=unsigned_fetch;unsupported_fetch[0]|=1u<<4;
    reject([&]{scene_material_fetch0_mode(unsupported_fetch);},"signed fetch0 Y rejects");
    unsupported_fetch=unsigned_fetch;unsupported_fetch[1]^=1;
    reject([&]{scene_material_fetch0_mode(unsupported_fetch);},"non-BC5 fetch0 rejects");
    unsupported_fetch=unsigned_fetch;unsupported_fetch[3]^=1u<<4;
    reject([&]{scene_material_fetch0_mode(unsupported_fetch);},"non-identity XY swizzle rejects");
    save("66ceee9ec0308680.frag.source",ps);
    save("scene_material_unsigned.frag.spv",code);
    const TitleSceneShaderRecipe shirt[]={
        {1,0x66CEEE9EC0308680ull,"a.vert.spv","scene_material.frag.spv"}};
    save("scene_material.frag.spv",code);
    TitleSceneShaderLibrary shirt_library(root,root,shirt);
    auto shirt_pair=shirt_library.select(vs,ps,4);
    check(shirt_pair && shirt_pair->pixel_fetch0_unsigned.source_words==ps &&
          shirt_pair->pixel_fetch0_unsigned.source_hash==0x66CEEE9EC0308680ull,
        "unsigned variant keeps exact guest shader provenance");
    check(consume_title_scene_shader(*shirt_pair,"scene_material_unsigned.frag.spv",
          0x66CEEE9EC0308680ull).spirv==code,"unsigned variant prepared for consumer");
    save("configured/scene_material_unsigned.frag.spv",revised);
    TitleSceneShaderLibrary override_shirt(root,configured,shirt,root);
    check(override_shirt.select(vs,ps,4)->pixel_fetch0_unsigned.spirv==revised &&
          override_shirt.select(vs,ps,4)->pixel.spirv==code,
        "unsigned companion uses the same configured-root precedence");
    save("configured/scene_material_unsigned.frag.spv",{});
    reject([&]{TitleSceneShaderLibrary bad(root,configured,shirt,root);},
        "malformed unsigned override cannot borrow valid fallback companion");
    std::filesystem::remove(root/"scene_material_unsigned.frag.spv");
    reject([&]{TitleSceneShaderLibrary bad(root,root,shirt);},"missing unsigned variant rejects before use");
    std::filesystem::remove_all(root);
    std::cout<<"scene shader cases="<<cases<<" failures="<<failures<<'\n';return failures?1:0;
}
