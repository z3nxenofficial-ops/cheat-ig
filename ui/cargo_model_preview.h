bool InventoryModelPreview(const BR_Config& c,int index,ImVec2& a,ImVec2& b){
    const auto e=InventoryItem(index);static RR_CARGO_BAG markers[RR_MAX_CARGO_BAGS];const int count=e.cargo?game_cargo_bags(markers,RR_MAX_CARGO_BAGS):game_item_markers(markers,RR_MAX_CARGO_BAGS);const RR_WORLD_SHAPE* shape=nullptr;
    for(int i=0;i<count;++i)if(markers[i].type_key==e.key&&markers[i].shape.parts>0&&markers[i].shape.parts<=RR_WORLD_SHAPE_PARTS){shape=&markers[i].shape;break;}if(!shape)return false;
    ImGui::SetCursorScreenPos(a);ImGui::InvisibleButton("cargo.preview.model",b-a,ImGuiButtonFlags_MouseButtonRight);Remember("cargo.preview.model");static float yaw=.45f;
    if(ImGui::IsItemActive()&&ImGui::IsMouseDragging(1))yaw=std::remainder(yaw+ImGui::GetIO().MouseDelta.x*.012f,2*IM_PI);if(ImGui::IsItemHovered()&&ImGui::IsMouseDoubleClicked(1))yaw=.45f;
    const RR_V3 center={(shape->low.x+shape->high.x)*.5f,(shape->low.y+shape->high.y)*.5f,(shape->low.z+shape->high.z)*.5f};const float extent=std::max({shape->high.x-shape->low.x,shape->high.y-shape->low.y,shape->high.z-shape->low.z,.01f}),scale=std::min(b.x-a.x,b.y-a.y)*.82f/extent;
    const auto midpoint=(a+b)*.5f;const float cs=std::cos(yaw),sn=std::sin(yaw),pc=std::cos(.25f),ps=std::sin(.25f);
    struct Vertex {ImVec2 xy;float z;};struct Triangle {Vertex v[3];float depth;ImU32 color;};static std::vector<Triangle> triangles;triangles.clear();static std::vector<Vertex> vertices;
    ImVec2 low{INFINITY,INFINITY},high{-INFINITY,-INFINITY};
    for(int p=0;p<shape->parts&&triangles.size()<40000;++p){RR_WORLD_MESH mesh;const auto& part=shape->part[p];if(!rr_wm_get(part.mesh,&mesh)||mesh.vertices>20000)continue;vertices.resize(mesh.vertices);
        for(unsigned i=0;i<mesh.vertices;++i){const float* v=mesh.position+i*3;const float* m=part.pose;const float x=m[0]*v[0]+m[1]*v[1]+m[2]*v[2]+m[3]-center.x,y=m[4]*v[0]+m[5]*v[1]+m[6]*v[2]+m[7]-center.y,z=m[8]*v[0]+m[9]*v[1]+m[10]*v[2]+m[11]-center.z;
            const float rx=cs*x+sn*z,rz=-sn*x+cs*z,ry=pc*y-ps*rz;vertices[i]={{midpoint.x+rx*scale,midpoint.y-ry*scale},ps*y+pc*rz};low=ImMin(low,vertices[i].xy);high=ImMax(high,vertices[i].xy);
        }
        for(unsigned t=0;t<mesh.triangles&&triangles.size()<40000;++t){Triangle tri;for(int k=0;k<3;++k)tri.v[k]=vertices[mesh.indices[t*3+k]];tri.depth=(tri.v[0].z+tri.v[1].z+tri.v[2].z)/3;
            const float ux=tri.v[1].xy.x-tri.v[0].xy.x,uy=tri.v[1].xy.y-tri.v[0].xy.y,uz=(tri.v[1].z-tri.v[0].z)*scale,vx=tri.v[2].xy.x-tri.v[0].xy.x,vy=tri.v[2].xy.y-tri.v[0].xy.y,vz=(tri.v[2].z-tri.v[0].z)*scale;
            const float nx=uy*vz-uz*vy,ny=uz*vx-ux*vz,nz=ux*vy-uy*vx,norm=std::sqrt(nx*nx+ny*ny+nz*nz);const float light=norm>0?.48f+.48f*std::abs((nx*.35f-ny*.7f+nz*.62f)/norm):.6f;
            const float blend=c.cargo_chams?c.cargo_cham_opacity*.01f:0;const int rgb=c.cargo_cham_color;const auto channel=[&](int base,int tint){return std::clamp(int((base*(1-blend)+tint*blend)*light),0,255);};tri.color=IM_COL32(channel(164,(rgb>>16)&255),channel(175,(rgb>>8)&255),channel(183,rgb&255),255);triangles.push_back(tri);
        }
    }
    if(triangles.empty())return false;std::sort(triangles.begin(),triangles.end(),[](const Triangle& x,const Triangle& y){return x.depth>y.depth;});auto* draw=ImGui::GetWindowDrawList();draw->PushClipRect(a,b,true);const auto flags=draw->Flags;draw->Flags&=~ImDrawListFlags_AntiAliasedFill;for(const auto& t:triangles)draw->AddTriangleFilled(t.v[0].xy,t.v[1].xy,t.v[2].xy,Tint(t.color));draw->Flags=flags;draw->PopClipRect();a=low;b=high;return true;
}
