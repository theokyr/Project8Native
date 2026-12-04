#include "native_renderer/texture_key_memo.h"
#include <iostream>
#include <string_view>

using namespace thps::native_renderer;
namespace {
TexturePacket texture() {
    TexturePacket t;t.width=t.height=4;t.row_bytes=16;
    t.mips={{2,2,8,64},{1,1,4,80}};
    t.shared_rgba=std::make_shared<const std::vector<uint8_t>>(84,37);
    return t;
}
struct Snapshot {
    std::vector<uint8_t> first=std::vector<uint8_t>(84,19);
    std::vector<uint8_t> second=std::vector<uint8_t>(84,211);
    bool* destroyed=nullptr;
    ~Snapshot(){if(destroyed)*destroyed=true;}
};
}
int main() {
    unsigned cases=0,failures=0;
    const auto check=[&](bool ok,std::string_view name) {
        ++cases;if(!ok){++failures;std::cerr<<"texture key memo: "<<name<<'\n';}
    };
    const TextureKeyMemo::Key first_key{0x123456789abcdef0ull,0xfedcba9876543210ull};
    const TextureKeyMemo::Key second_key{31,73};
    auto original=texture();TextureKeyMemo memo;
    check(memo.capacity()==2048 && !memo.size(),"default bounded empty memo");
    check(TextureKeyMemo::eligible(original) && !memo.lookup(original),"immutable owner initially misses");
    const auto references=original.shared_rgba.use_count();
    check(memo.remember(original,first_key),"remember first key");
    check(original.shared_rgba.use_count()==references,"remember adds no strong owner");
    check(memo.lookup(original)==first_key,"same descriptor and owner reuses key");
    check(original.shared_rgba.use_count()==references,"lookup adds no persistent strong owner");
    check(memo.remember(original,first_key) && memo.size()==1,"identical remember is idempotent");
    check(!memo.remember(original,second_key) && memo.lookup(original)==first_key,
          "contradictory key never replaces immutable entry");
    auto copied=original;
    check(memo.lookup(copied)==first_key,"packet copy retains owner identity");
    auto unrelated=texture();
    check(!memo.lookup(unrelated),"equal bytes under a new owner require hashing");

    const auto different=[&](const char* name,auto change) {
        auto changed=original;change(changed);
        check(!memo.lookup(changed),name);
        check(memo.lookup(original)==first_key,"descriptor miss preserves original key");
    };
    // These are descriptor identity checks. Production validates whole packets
    // before invoking the memo; individual changed shapes need not form draws.
#define DIFFERENT(field,value) different(#field,[](auto& t){t.field=value;})
    DIFFERENT(width,8);DIFFERENT(height,8);DIFFERENT(row_bytes,32);
    DIFFERENT(format,TexturePacket::Format::bc1_rgba);
    DIFFERENT(dimension,TexturePacket::Dimension::cube);
    DIFFERENT(min_filter,TexturePacket::Filter::linear);
    DIFFERENT(mag_filter,TexturePacket::Filter::linear);
    DIFFERENT(mip_filter,TexturePacket::Filter::linear);
    DIFFERENT(max_anisotropy,4);
    DIFFERENT(address_u,TexturePacket::Address::repeat);
    DIFFERENT(address_v,TexturePacket::Address::repeat);
    DIFFERENT(mips[0].width,3);DIFFERENT(mips[0].height,3);
    DIFFERENT(mips[0].row_bytes,12);DIFFERENT(mips[0].offset,68);
    DIFFERENT(mips[1].width,2);DIFFERENT(mips[1].height,2);
    DIFFERENT(mips[1].row_bytes,8);DIFFERENT(mips[1].offset,76);
#undef DIFFERENT
    different("mip count",[](auto& t){t.mips.pop_back();});
    different("mip order",[](auto& t){std::swap(t.mips[0],t.mips[1]);});
    auto largest=original;largest.mips.resize(TextureKeyMemo::maximum_mips);
    check(TextureKeyMemo::eligible(largest) && memo.remember(largest,second_key),"maximum fixed mip storage accepted");
    check(memo.lookup(largest)==second_key,"maximum mip descriptor reuses key");
    auto excessive=largest;excessive.mips.push_back({});
    check(!TextureKeyMemo::eligible(excessive) && !memo.lookup(excessive) && !memo.remember(excessive,first_key),
          "oversized mip descriptor bypasses without allocation");
    auto inline_texture=original;inline_texture.rgba.assign(84,37);inline_texture.shared_rgba.reset();
    check(!TextureKeyMemo::eligible(inline_texture) && !memo.lookup(inline_texture) &&
          !memo.remember(inline_texture,first_key),"mutable inline storage always bypasses");
    inline_texture.rgba[0]^=1;
    check(!memo.lookup(inline_texture),"inline mutation cannot hit a remembered key");
    auto mixed=original;mixed.rgba={1};
    check(!TextureKeyMemo::eligible(mixed) && !memo.remember(mixed,first_key),"mixed storage conservatively bypasses");

    // An alias can point to a vector without owning anything. Merely testing
    // operator bool would admit storage whose lifetime the memo cannot verify.
    const std::vector<uint8_t> external(84,37);
    auto nonowning=original;
    nonowning.shared_rgba=std::shared_ptr<const std::vector<uint8_t>>(std::shared_ptr<const void>{},&external);
    check(nonowning.shared_rgba && nonowning.shared_rgba.use_count()==0 &&
          !TextureKeyMemo::eligible(nonowning) && !memo.remember(nonowning,first_key),
          "nonnull alias without ownership bypasses");

    // One snapshot/control block can expose different vector members.
    auto snapshot=std::make_shared<Snapshot>();
    auto alias_a=original,alias_b=original;
    alias_a.shared_rgba={snapshot,&snapshot->first};alias_b.shared_rgba={snapshot,&snapshot->second};
    check(!alias_a.shared_rgba.owner_before(alias_b.shared_rgba) &&
          !alias_b.shared_rgba.owner_before(alias_a.shared_rgba),"aliased vectors share the test owner");
    check(memo.remember(alias_a,first_key) && !memo.lookup(alias_b),"same owner different vector misses");
    check(memo.remember(alias_b,second_key) && memo.lookup(alias_a)==first_key && memo.lookup(alias_b)==second_key,
          "different aliased vectors retain distinct keys");

    // Two live control blocks can even expose the exact same vector address.
    // No-op deleters are only a fixture: external has a longer scoped lifetime.
    auto owner_a=original,owner_b=original;
    owner_a.shared_rgba={&external,[](const auto*){}};
    owner_b.shared_rgba={&external,[](const auto*){}};
    check(owner_a.shared_rgba.get()==owner_b.shared_rgba.get() &&
          (owner_a.shared_rgba.owner_before(owner_b.shared_rgba) || owner_b.shared_rgba.owner_before(owner_a.shared_rgba)),
          "same address distinct owner fixture");
    check(memo.remember(owner_a,first_key) && !memo.lookup(owner_b),"same address new live owner misses");
    owner_a.shared_rgba.reset();
    check(!memo.lookup(owner_b) && memo.remember(owner_b,second_key) && memo.lookup(owner_b)==second_key,
          "expired address identity cannot supply a stale key");

    bool destroyed=false;TextureKeyMemo lifetime;
    auto held=original;
    {
        auto owner=std::make_shared<Snapshot>();owner->destroyed=&destroyed;
        held.shared_rgba={owner,&owner->first};
        const auto before=owner.use_count();
        check(lifetime.remember(held,first_key) && owner.use_count()==before,
              "snapshot memo does not change eviction use count");
    }
    check(!destroyed && lifetime.lookup(held)==first_key,"packet alone keeps snapshot alive");
    held.shared_rgba.reset();
    check(destroyed,"snapshot dies while weak memo still exists");
    check(lifetime.prune_expired()==1 && lifetime.size()==0 && lifetime.prune_expired()==0,
          "expired ownership and control block are pruned");

    TextureKeyMemo bounded(2);
    const auto storage=bounded.capacity_bytes();
    check(storage>0,"reserved descriptor storage is observable");
    auto a=texture(),b=texture(),c=texture();
    check(bounded.remember(a,first_key) && bounded.remember(b,second_key) && bounded.size()==2,
          "configured capacity filled");
    check(!bounded.remember(c,{89,97}) && bounded.size()==2 && !bounded.lookup(c) && bounded.capacity_bytes()==storage,
          "full live capacity uses uncached fallback");
    check(bounded.lookup(a)==first_key && bounded.lookup(b)==second_key,
          "full capacity preserves existing reuse");
    a.shared_rgba.reset();
    check(bounded.remember(c,{89,97}) && bounded.size()==2 && bounded.lookup(c)==TextureKeyMemo::Key{89,97},
          "expired slot is reused without capacity growth");
    const auto held_count=b.shared_rgba.use_count();bounded.clear();
    check(!bounded.size() && !bounded.lookup(b) && b.shared_rgba.use_count()==held_count && bounded.capacity_bytes()==storage,
          "clear drops memo only and leaves payload ownership unchanged");
    for(size_t invalid:{size_t(0),TextureKeyMemo::maximum_entries+1}) {
        bool rejected=false;try {TextureKeyMemo bad(invalid);}catch(const std::invalid_argument&){rejected=true;}
        check(rejected,"invalid capacity rejected");
    }
    std::cout<<"texture key memo cases="<<cases<<" failed="<<failures<<" cpu_only=true weak_ownership=true\n";
    return failures?1:0;
}
