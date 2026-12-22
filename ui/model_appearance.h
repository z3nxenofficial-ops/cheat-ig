#pragma once
#include <imgui.h>
namespace RobRunUI {
// Preview-only material data. It never changes a live entity or game material.
struct ModelAppearance {
    int visible=-1,invisible=-1;
    ImVec4 visibleColor{1,1,1,1},invisibleColor{1,1,1,1};
    float metalness=.65f,tint=1;
    bool enabled=false,glow=false;
    bool operator==(const ModelAppearance& other) const {
        const auto equal=[](ImVec4 a,ImVec4 b){return a.x==b.x&&a.y==b.y&&a.z==b.z&&a.w==b.w;};
        return visible==other.visible&&invisible==other.invisible&&equal(visibleColor,other.visibleColor)&&equal(invisibleColor,other.invisibleColor)&&
            metalness==other.metalness&&tint==other.tint&&enabled==other.enabled&&glow==other.glow;
    }
    bool HiddenSample() const{return enabled&&invisible>=0;}
    static constexpr float HiddenFraction=.38f;
};
}
