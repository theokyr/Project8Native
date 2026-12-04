#pragma once
#include "draw_packet.h"
#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>

namespace thps::native_renderer {
// Memoizes the existing FD16 content key, never the transport's sent dictionary.
// Callers must first validate the packet and honor shared_rgba's immutable
// payload contract. A const shared_ptr cannot detect an external mutable alias.
// No entry owns payload bytes or keeps a TitleTextureSnapshot alive. Access is
// single-threaded, or protected by the publisher's existing mutex.
class TextureKeyMemo {
public:
    using Key=std::pair<uint64_t,uint64_t>;
    static constexpr size_t maximum_entries=2048;
    static constexpr size_t maximum_mips=12; // validate_packet's mip bound.

    explicit TextureKeyMemo(size_t capacity=maximum_entries):capacity_(capacity) {
        if(!capacity || capacity>maximum_entries)
            throw std::invalid_argument("Texture key memo capacity");
        entries_.reserve(capacity);
    }
    // Inline or mixed storage is deliberately not memoized. The ownership test
    // also rejects a nonnull alias constructed from an empty shared_ptr.
    static bool eligible(const TexturePacket& texture) noexcept {
        return texture.shared_rgba && texture.shared_rgba.use_count()!=0 &&
            texture.rgba.empty() && texture.mips.size()<=maximum_mips;
    }
    std::optional<Key> lookup(const TexturePacket& texture) {
        prune_expired();
        if(!eligible(texture))return {};
        const auto descriptor=describe(texture);
        for(const auto& entry:entries_)
            if(matches(entry,texture,descriptor))return entry.key;
        return {};
    }
    // False means uncached fallback, not a packet failure. Never evict a live
    // entry or replace a key that contradicts the immutable-owner contract.
    bool remember(const TexturePacket& texture,Key key) {
        prune_expired();
        if(!eligible(texture))return false;
        const auto descriptor=describe(texture);
        for(const auto& entry:entries_)
            if(matches(entry,texture,descriptor))return entry.key==key;
        if(entries_.size()==capacity_)return false;
        entries_.push_back({texture.shared_rgba,texture.shared_rgba.get(),descriptor,key});
        return true;
    }
    size_t prune_expired() {
        const auto before=entries_.size();
        std::erase_if(entries_,[](const Entry& entry){return entry.owner.expired();});
        return before-entries_.size();
    }
    void clear() noexcept {entries_.clear();}
    size_t size() const noexcept {return entries_.size();}
    size_t capacity() const noexcept {return capacity_;}
    size_t capacity_bytes() const noexcept {return entries_.capacity()*sizeof(Entry);}

private:
    struct Descriptor {
        uint32_t width=0,height=0,row_bytes=0;
        TexturePacket::Format format{};
        TexturePacket::Dimension dimension{};
        TexturePacket::Filter min_filter{},mag_filter{},mip_filter{};
        uint32_t max_anisotropy=0;
        TexturePacket::Address address_u{},address_v{};
        size_t payload_size=0,mip_count=0;
        std::array<TexturePacket::MipLevel,maximum_mips> mips{};
        bool operator==(const Descriptor&) const=default;
    };
    struct Entry {
        std::weak_ptr<const std::vector<uint8_t>> owner;
        const std::vector<uint8_t>* payload=nullptr; // Identity only, never dereferenced.
        Descriptor descriptor;
        Key key;
    };
    static Descriptor describe(const TexturePacket& texture) noexcept {
        Descriptor result;
        result.width=texture.width;result.height=texture.height;result.row_bytes=texture.row_bytes;
        result.format=texture.format;result.dimension=texture.dimension;
        result.min_filter=texture.min_filter;result.mag_filter=texture.mag_filter;result.mip_filter=texture.mip_filter;
        result.max_anisotropy=texture.max_anisotropy;result.address_u=texture.address_u;result.address_v=texture.address_v;
        result.payload_size=texture.shared_rgba->size();result.mip_count=texture.mips.size();
        std::copy(texture.mips.begin(),texture.mips.end(),result.mips.begin());
        return result;
    }
    static bool matches(const Entry& entry,const TexturePacket& texture,const Descriptor& descriptor) noexcept {
        // Ownership alone is insufficient: one control block can alias several
        // vector members. Pointer equality alone permits allocator address reuse.
        return entry.payload==texture.shared_rgba.get() &&
            !entry.owner.owner_before(texture.shared_rgba) &&
            !texture.shared_rgba.owner_before(entry.owner) && entry.descriptor==descriptor;
    }
    size_t capacity_;
    // Each descriptor has fixed storage; no mip or payload allocation can grow
    // with incoming data. Expired weak entries release their control blocks.
    std::vector<Entry> entries_;
};
}
