#pragma once
#include "title_clear_inputs.h"
#include <map>

namespace thps::native_renderer {
struct TitleSceneClearDependency {
    TitleClearInputs clear;
    std::vector<TitleSceneNoOp> no_ops;
};
// CPU operation order owns this history. GPU consumption cannot advance it.
// A scene outcome may be revised during its own shader finalization, before
// the next CPU operation. Unknown intervening operations break the dependency.
class TitleSceneClearHistory {
    struct State {
        TitleOperationIdentity latest;
        std::optional<TitleClearInputs> clear;
        std::vector<TitleSceneNoOp> no_ops;
        std::optional<TitleSceneNoOp> scene;
    };
    std::map<uint32_t,State> states_;
    State& advance(const TitleOperationIdentity& id) {
        if(!id.frame.device || !id.call || !id.order || id.order>4096)
            throw Error(ErrorCode::invalid_input,"CPU clear history operation identity");
        auto it=states_.find(id.frame.device);
        if(it==states_.end()) {
            if(states_.size()>=8)throw Error(ErrorCode::backpressure,"CPU clear history device limit");
            it=states_.emplace(id.frame.device,State{}).first;
        }
        auto& s=it->second;
        if(s.latest.call && (id.call<s.latest.call ||
           (id.frame==s.latest.frame && id.order<=s.latest.order) ||
           id.frame.present_count<s.latest.frame.present_count))
            throw Error(ErrorCode::invalid_input,"CPU clear history operation did not advance");
        if(s.latest.frame!=id.frame){s.clear.reset();s.no_ops.clear();s.scene.reset();}
        s.latest=id;return s;
    }
public:
    void cleared(const TitleClearInputs& clear) {
        auto& s=advance(clear.operation);s.clear=clear;s.no_ops.clear();s.scene.reset();
    }
    std::optional<TitleSceneClearDependency> begin(const TitleOperationIdentity& id) {
        if(id.entry!=0x823B4710 || id.segment)
            throw Error(ErrorCode::invalid_input,"CPU clear history indexed scope");
        if(auto it=states_.find(id.frame.device);it!=states_.end() && id.call<=it->second.latest.call)
            throw Error(ErrorCode::invalid_input,"CPU clear history indexed call did not advance");
        auto& s=advance(id);
        if(s.scene) {
            if(s.clear && qualified_title_scene_no_op(s.scene->reason) &&
               s.scene->operation.order==s.clear->operation.order+s.no_ops.size()+1) {
                if(s.no_ops.size()>=4096)throw Error(ErrorCode::backpressure,"CPU clear history no-op limit");
                s.no_ops.push_back(*s.scene);
            } else {s.clear.reset();s.no_ops.clear();}
        }
        s.scene=TitleSceneNoOp{id,TitleSceneNoOpReason::none};
        if(!s.clear || s.clear->operation.order+s.no_ops.size()+1!=id.order) {
            s.clear.reset();s.no_ops.clear();return {};
        }
        return TitleSceneClearDependency{*s.clear,s.no_ops};
    }
    void outcome(const TitleOperationIdentity& id,TitleSceneNoOpReason reason) {
        auto it=states_.find(id.frame.device);
        if(it==states_.end() || it->second.latest!=id || !it->second.scene ||
           it->second.scene->operation!=id ||
           (reason!=TitleSceneNoOpReason::none && !qualified_title_scene_no_op(reason)))
            throw Error(ErrorCode::invalid_input,"CPU clear history outcome scope");
        it->second.scene->reason=reason;
    }
};
}
