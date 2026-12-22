#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

// Menu-local procedural surface. The caller supplies an isolated render context;
// this owns only a small UI texture, never a swap chain or game scene resource.
namespace MenuBackdrop {
using Microsoft::WRL::ComPtr;
struct Renderer {
    struct Parameters {
        float width=0,height=0,time=0,strength=1;ImVec4 accent{},base{};
        float headerHeight=0,headerStrength=.24f,padding[2]{};ImVec4 headerColor{};
    } parameters;
    static_assert(sizeof(Parameters)==80);
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11DepthStencilState> depth;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11RenderTargetView> target;
    unsigned width=0,height=0,allocations=0;
    uint64_t frames=0;
    bool enabled=false,requested=false,failed=false;
    std::string error;
    void Reset(){*this=Renderer{};}
    void Begin(ID3D11Device* next,bool visible=true){
        if(device.Get()!=next){Reset();device=next;}
        requested=false;enabled=visible&&next;
    }
    bool Create(){
        constexpr char shader[]=R"(
cbuffer Parameters : register(b0) {
    float2 extent; float seconds; float strength;
    float4 accent; float4 baseColor;
    float headerHeight; float headerStrength; float2 padding;
    float4 headerColor;
};
struct Vertex {float4 position:SV_Position;float2 uv:TEXCOORD0;};
Vertex VS(uint id:SV_VertexID){
    Vertex v;v.uv=float2((id<<1)&2,id&2);
    v.position=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);return v;
}
float Ellipse(float2 p,float2 center,float2 radius){
    return (length((p-center)/radius)-1)*min(radius.x,radius.y);
}
float3 Ribbon(float distance,float weight,float shine){
    float d=abs(distance),aa=max(fwidth(distance),0.0008);
    float core=1-smoothstep(aa*.15,aa*1.25,d);
    float halo=exp(-d*50)*.090;
    float bloom=exp(-d*16)*.065;
    float haze=exp(-d*4.5)*.026;
    float inner=(1-smoothstep(-.20,.12,distance))*.014;
    float side=smoothstep(-.05,.05,distance);
    float3 tint=lerp(accent.rgb*float3(.62,1,.74),accent.rgb,side);
    float3 rim=lerp(accent.rgb,float3(1,1,1),.15+.10*shine);
    return (rim*core*(.25+.08*shine)+tint*(halo+bloom+haze)+accent.rgb*inner)*weight;
}
float4 PS(Vertex v):SV_Target{
    float t=seconds*.34;
    float bodyHeight=max(extent.y-headerHeight,1);
    float yPixels=v.uv.y*extent.y;
    float2 bodyUV=float2(v.uv.x,(yPixels-headerHeight)/bodyHeight);
    float aspect=extent.x/bodyHeight;
    float2 p=(bodyUV-.5)*float2(aspect,1);
    float2 q=p;
    q.x+=.05*sin(p.y*2.7+t*.47);
    q.y+=.04*sin(p.x*2.2-t*.55);
    float d0=Ellipse(q,float2(.45+.24*sin(t*.45),-.02+.15*cos(t*.55)),float2(.88+.10*cos(t*.42),.97+.14*sin(t*.31)));
    float d1=Ellipse(q,float2(.95+.18*cos(t*.38),.97+.20*sin(t*.32)),float2(1.04,.73+.10*cos(t*.30)));
    float d2=Ellipse(q,float2(-.75+.19*sin(t*.40),-.82+.13*cos(t*.49)),float2(1.30,.80));
    float quietTop=lerp(.62,1,smoothstep(0,.65,bodyUV.y));
    float shine=.5+.5*sin(q.x*2.1-q.y*1.7-t*.65);
    float3 light=Ribbon(d0,.85,shine)+Ribbon(d1,1,1-shine*.6)+Ribbon(d2,.35,shine*.6);
    // The panel edges pick up nearby ribbons, rather than a uniform border glow.
    float2 border=min(v.uv,1-v.uv)*extent/bodyHeight;
    float edgeDistance=max(0,min(border.x,border.y));
    float nearby=exp(-abs(d0)*8)*.85+exp(-abs(d1)*8)+exp(-abs(d2)*8)*.35;
    float edgeGlow=nearby*(exp(-edgeDistance*18)*.070+exp(-edgeDistance*100)*.018);
    light+=accent.rgb*float3(.72,1,.68)*edgeGlow;
    // One coordinate field continues through both regions. Only its lighting
    // fades down behind the tabs, keeping the curves joined at the divider.
    float headerSpan=max(headerHeight,1);
    float bodyBlend=headerHeight>0?smoothstep(headerSpan*.84,headerSpan*1.28,yPixels):1;
    float3 background=lerp(headerColor.rgb,baseColor.rgb,bodyBlend);
    float exposure=lerp(headerStrength,1,bodyBlend);
    float vignette=1-.10*saturate(dot(v.uv-.5,v.uv-.5)*1.8);
    return float4(saturate((background+light*strength*quietTop*exposure)*vignette),1);
})";
        ComPtr<ID3DBlob> vs,ps,diagnostic;
        if(FAILED(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"VS","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,&diagnostic))||
           FAILED(D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"PS","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ps,&diagnostic))||
           FAILED(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex))||
           FAILED(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&pixel))){
            failed=true;if(diagnostic)error.assign(static_cast<const char*>(diagnostic->GetBufferPointer()),diagnostic->GetBufferSize());return false;
        }
        D3D11_BUFFER_DESC cb{};cb.ByteWidth=sizeof(Parameters);cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_BLEND_DESC bd{};bd.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        D3D11_DEPTH_STENCIL_DESC ds{};ds.DepthEnable=FALSE;ds.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;ds.DepthFunc=D3D11_COMPARISON_ALWAYS;
        D3D11_RASTERIZER_DESC rs{};rs.FillMode=D3D11_FILL_SOLID;rs.CullMode=D3D11_CULL_NONE;rs.DepthClipEnable=TRUE;
        failed=FAILED(device->CreateBuffer(&cb,nullptr,&constants))||FAILED(device->CreateBlendState(&bd,&blend))||
            FAILED(device->CreateDepthStencilState(&ds,&depth))||FAILED(device->CreateRasterizerState(&rs,&raster));
        return !failed;
    }
    bool Resources(unsigned w,unsigned h){
        if(w==width&&h==height&&target&&view)return true;
        target.Reset();view.Reset();texture.Reset();width=w;height=h;
        D3D11_TEXTURE2D_DESC td{};td.Width=w;td.Height=h;td.MipLevels=td.ArraySize=td.SampleDesc.Count=1;
        td.Format=DXGI_FORMAT_R8G8B8A8_UNORM;td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
        failed=FAILED(device->CreateTexture2D(&td,nullptr,&texture))||FAILED(device->CreateShaderResourceView(texture.Get(),nullptr,&view))||
            FAILED(device->CreateRenderTargetView(texture.Get(),nullptr,&target));
        if(!failed)++allocations;return !failed;
    }
    bool Draw(ImDrawList* draw,ImVec2 min,ImVec2 max,float time,const ImVec4& accent,const ImVec4& base,float strength=1,float headerHeight=0,const ImVec4& headerColor=ImVec4{}){
        if(!enabled||!device||failed||!std::isfinite(time)||!std::isfinite(strength)||!std::isfinite(headerHeight)||strength<=0)return false;
        const auto scale=ImGui::GetIO().DisplayFramebufferScale;
        const float w=(max.x-min.x)*scale.x,h=(max.y-min.y)*scale.y;
        if(!std::isfinite(w)||!std::isfinite(h)||w<1||h<1||w>8192||h>8192)return false;
        if((!pixel&&!Create())||!Resources(unsigned(std::ceil(w)),unsigned(std::ceil(h))))return false;
        parameters={};parameters.width=float(width);parameters.height=float(height);parameters.time=time;
        parameters.strength=std::min(strength,2.f);parameters.accent=accent;parameters.base=base;
        parameters.headerHeight=std::clamp(headerHeight*float(height)/(max.y-min.y),0.f,float(height)-1);parameters.headerColor=headerColor;requested=true;
        const auto corners=parameters.headerHeight>0?ImDrawFlags_RoundCornersRight:ImDrawFlags_RoundCornersBottomRight;
        draw->AddImageRounded(ImTextureRef(reinterpret_cast<ImTextureID>(view.Get())),min,max,{0,0},{1,1},IM_COL32_WHITE,10,corners);
        return true;
    }
    bool Flush(ID3D11DeviceContext* context){
        if(!requested||!context||!target||failed)return false;
        context->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* empty=nullptr;context->PSSetShaderResources(0,1,&empty);
        auto* output=target.Get();context->OMSetRenderTargets(1,&output,nullptr);
        context->OMSetBlendState(blend.Get(),nullptr,0xFFFFFFFF);context->OMSetDepthStencilState(depth.Get(),0);context->RSSetState(raster.Get());
        const D3D11_VIEWPORT viewport{0,0,float(width),float(height),0,1};context->RSSetViewports(1,&viewport);
        context->IASetInputLayout(nullptr);context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->GSSetShader(nullptr,nullptr,0);context->HSSetShader(nullptr,nullptr,0);context->DSSetShader(nullptr,nullptr,0);
        context->VSSetShader(vertex.Get(),nullptr,0);context->PSSetShader(pixel.Get(),nullptr,0);
        auto* cb=constants.Get();context->UpdateSubresource(cb,0,nullptr,&parameters,0,0);context->PSSetConstantBuffers(0,1,&cb);
        context->Draw(3,0);context->OMSetRenderTargets(0,nullptr,nullptr);++frames;return true;
    }
};
inline Renderer current;
}
