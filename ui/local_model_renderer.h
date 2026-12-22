#pragma once
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <array>
#include <vector>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include "../rr_preview.h"
#include "../rr_cham_model.h"
#include "model_appearance.h"

namespace RobRunUI::ModelPreview {
using Microsoft::WRL::ComPtr;
struct LegacyVertex {float position[3],normal[3],uv[2];};
struct Vertex {float position[3],normal[3],uv[2],tint[4]{1,1,1,1};};
struct LegacyBatch {unsigned first,count;int texture;float color[4];};
struct ColoredBatch {unsigned first,count;int texture;float color[4];float unlit,alphaCutoff;};
struct Batch {unsigned first,count;int texture;float color[4];float unlit=0,alphaCutoff=.2f;unsigned blend=0;float gloss=0,roughness=.5f,emission=0,reserved=0;int mask=-1;float skin[4]{1,1,1,0};};
struct Header {char magic[8];unsigned vertices,indices,batches,images,bones;};
static_assert(sizeof(Header)==28&&sizeof(Vertex)==48&&sizeof(Batch)==76&&sizeof(ColoredBatch)==36&&sizeof(LegacyVertex)==32&&sizeof(LegacyBatch)==28);
struct Constants {float halfX,halfY,centerX,centerY,c,s,zmin,zrange,color[4],pitchC=1,pitchS=0,unlit=0,alphaCutoff=.2f,blend=0,gloss=0,roughness=.5f,emission=0;
    float layer[4]{},visibleColor[4]{},hiddenColor[4]{},finish[4]{},skin[4]{};
};
static_assert(sizeof(Constants)==160);
struct Mesh {
    std::vector<Vertex> vertices;std::vector<Batch> batches;
    std::vector<ComPtr<ID3D11ShaderResourceView>> textures;
    ComPtr<ID3D11Buffer> vb,ib;std::array<std::array<float,3>,16> joints{};unsigned valid=0;
    std::array<float,3> low{},high{};
};
struct Renderer {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext1> context;ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11InputLayout> input;
    ComPtr<ID3D11Buffer> constants;ComPtr<ID3D11SamplerState> sampler;ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11BlendState> blend,translucent,additive;ComPtr<ID3D11DepthStencilState> depth,readDepth;
    ComPtr<ID3D11RenderTargetView> target;ComPtr<ID3D11ShaderResourceView> image,white;ComPtr<ID3D11DepthStencilView> zbuffer;
    Mesh mesh;int hero=-1;float angle=999;Constants projection{};ModelAppearance appearance{};bool attempted=false,ready=false,loaded=false;
};
inline Renderer renderer,chamsRenderer;
inline void Reset(){renderer=Renderer{};chamsRenderer=Renderer{};}
inline void UseDevice(ID3D11Device* device){if(renderer.device.Get()!=device){Reset();renderer.device=chamsRenderer.device=device;}}
inline bool Texture(const BYTE* bytes,unsigned count,ComPtr<ID3D11ShaderResourceView>& out){
    auto& r=renderer;const auto co=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    struct Cleanup {bool active;~Cleanup(){if(active)CoUninitialize();}} cleanup{SUCCEEDED(co)};
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICStream> stream;ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;ComPtr<IWICFormatConverter> converter;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||FAILED(factory->CreateStream(&stream))||
       FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes),count))||FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder))||
       FAILED(decoder->GetFrame(0,&frame))||FAILED(factory->CreateFormatConverter(&converter))||
       FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return false;
    UINT w=0,h=0;if(FAILED(converter->GetSize(&w,&h))||!w||!h||w>1024||h>1024)return false;
    std::vector<BYTE> pixels(size_t(w)*h*4);if(FAILED(converter->CopyPixels(nullptr,w*4,UINT(pixels.size()),pixels.data())))return false;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=w;desc.Height=h;desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{pixels.data(),w*4,0};ComPtr<ID3D11Texture2D> texture;
    return SUCCEEDED(r.device->CreateTexture2D(&desc,&initial,&texture))&&SUCCEEDED(r.device->CreateShaderResourceView(texture.Get(),nullptr,&out));
}
inline bool Initialize(){
    auto& r=renderer;if(r.attempted)return r.ready;r.attempted=true;if(!r.device)return false;
    ComPtr<ID3D11Device1> device;ComPtr<ID3D11DeviceContext> immediate;r.device->GetImmediateContext(&immediate);
    const auto level=r.device->GetFeatureLevel();const unsigned flags=(r.device->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED)?D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
    if(FAILED(r.device.As(&device))||FAILED(immediate.As(&r.context))||FAILED(device->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),nullptr,&r.isolated)))return false;
    constexpr char shader[]=R"(
cbuffer Settings:register(b0){float halfX,halfY,centerX,centerY,c,s,zmin,zrange;float4 color;float pitchC,pitchS,unlit,alphaCutoff;float blend,gloss,roughness,emission;float4 layer,visibleColor,hiddenColor,finish,skin;};
struct Input{float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float4 tint:COLOR;};
struct Output{float4 position:SV_POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float4 tint:COLOR;float previewX:TEXCOORD1;};
float3 turn(float3 p){float3 v=float3(c*p.x+s*p.z,p.y,-s*p.x+c*p.z);return float3(v.x,pitchC*v.y-pitchS*v.z,pitchS*v.y+pitchC*v.z);}
Output VS(Input v){Output o;float3 p=turn(v.position);o.position=float4((p.x-centerX)/halfX,(p.y-centerY)/halfY,.8-(p.z-zmin)/zrange*.6,1);o.previewX=o.position.x;o.normal=turn(v.normal);o.uv=float2(v.uv.x,1-v.uv.y);o.tint=v.tint;return o;}
Texture2D diffuse:register(t0);Texture2D skinMask:register(t1);SamplerState linearWrap:register(s0);
float4 PS(Output v):SV_TARGET{
 float4 a=diffuse.Sample(linearWrap,v.uv)*color*v.tint;clip(a.a-alphaCutoff);
 a.rgb*=lerp(float3(1,1,1),skin.rgb,skinMask.Sample(linearWrap,v.uv).a*skin.a);
 float3 n=normalize(v.normal),l=normalize(float3(-.3,.7,1));
 float light=.48+.52*saturate(dot(n,l));float3 rgb=a.rgb*lerp(light,1,saturate(unlit));
 if(gloss>0){
  float3 h=normalize(l+float3(0,0,1));float power=lerp(96,8,saturate(roughness));
  float spec=pow(saturate(dot(n,h)),power);
  float rim=pow(1-abs(n.z),3);
  float top=pow(saturate(dot(n,normalize(float3(.05,.9,.45)))),9);
  rgb+=gloss*(float3(.74,.84,1)*(spec*.8+rim*.18)+float3(.65,.75,.95)*top*.35);
 }
 // Native glow intensities target an HDR scene. Compress them before adding
 // to the SDR preview so the shell cannot wash out the printed texture.
 if(blend>1.5){float3 energy=max(rgb,0)*(1+emission);rgb=.22*energy/(1+energy);}
 if(layer.z>.5){
  bool hidden=layer.y>=0&&v.previewX<layer.w;
  float style=hidden?layer.y:layer.x;float4 selected=hidden?hiddenColor:visibleColor;
  if(style>=0){
   float3 tint=lerp(float3(1,1,1),selected.rgb,saturate(finish.y));
   float3 material=tint;
   if(style>1.5&&style<2.5)material=rgb*tint;
   else if(style>.5&&style<1.5)material=tint*1.35+pow(1-abs(n.z),2)*tint*.3;
   else if(style>9.5&&style<10.5){
    float ndl=saturate(dot(n,l));float3 view=float3(0,0,1);
    float spec=pow(saturate(dot(n,normalize(l+view))),58);
    float broad=pow(saturate(dot(n,normalize(float3(.6,.35,.9)))),18);
    float fresnel=pow(1-saturate(abs(n.z)),5);
    material=tint*(.24+.62*ndl)+tint*(spec*1.05+broad*.32+fresnel*.2)+float3(1,1,1)*spec*.24;
   }
   else if(style>5.5){
    float spec=pow(saturate(dot(n,normalize(l+float3(0,0,1)))),lerp(18,96,finish.x));
    material=tint*(.28+.72*saturate(dot(n,l)))+spec*lerp(float3(.65,.65,.65),tint,finish.x)*1.6;
   }
   if(finish.z>.5)material+=tint*(.12+pow(1-abs(n.z),3)*.3);
   if(hidden){rgb=material;a.a*=selected.a;}
   else rgb=lerp(rgb,material,saturate(selected.a));
  }
 }
 return float4(rgb,a.a);
}
)";
    ComPtr<ID3DBlob> vs,ps,errors;
    if(FAILED(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"VS","vs_4_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,&errors))||
       FAILED(D3DCompile(shader,sizeof(shader),nullptr,nullptr,nullptr,"PS","ps_4_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ps,&errors))||
       FAILED(r.device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&r.vs))||FAILED(r.device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&r.ps)))return false;
    const D3D11_INPUT_ELEMENT_DESC attributes[]{{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},{"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},{"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},{"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,32,D3D11_INPUT_PER_VERTEX_DATA,0}};
    if(FAILED(r.device->CreateInputLayout(attributes,4,vs->GetBufferPointer(),vs->GetBufferSize(),&r.input)))return false;
    D3D11_BUFFER_DESC cb{};cb.ByteWidth=sizeof(Constants);cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;cb.Usage=D3D11_USAGE_DEFAULT;
    D3D11_SAMPLER_DESC sampler{};sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;sampler.MaxLOD=D3D11_FLOAT32_MAX;
    D3D11_RASTERIZER_DESC raster{};raster.FillMode=D3D11_FILL_SOLID;raster.CullMode=D3D11_CULL_NONE;raster.DepthClipEnable=TRUE;
    D3D11_BLEND_DESC blend{};auto& b=blend.RenderTarget[0];b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_ZERO;b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD;b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    D3D11_DEPTH_STENCIL_DESC depth{};depth.DepthEnable=TRUE;depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;depth.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
    if(FAILED(r.device->CreateBuffer(&cb,nullptr,&r.constants))||FAILED(r.device->CreateSamplerState(&sampler,&r.sampler))||FAILED(r.device->CreateRasterizerState(&raster,&r.raster))||
       FAILED(r.device->CreateBlendState(&blend,&r.blend))||FAILED(r.device->CreateDepthStencilState(&depth,&r.depth)))return false;
    b.BlendEnable=TRUE;b.SrcBlend=D3D11_BLEND_SRC_ALPHA;b.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;b.SrcBlendAlpha=D3D11_BLEND_ONE;b.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
    if(FAILED(r.device->CreateBlendState(&blend,&r.translucent)))return false;
    b.DestBlend=D3D11_BLEND_ONE;
    if(FAILED(r.device->CreateBlendState(&blend,&r.additive)))return false;
    depth.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
    if(FAILED(r.device->CreateDepthStencilState(&depth,&r.readDepth)))return false;
    D3D11_TEXTURE2D_DESC desc{};desc.Width=512;desc.Height=768;desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    if(FAILED(r.device->CreateTexture2D(&desc,nullptr,&texture))||FAILED(r.device->CreateRenderTargetView(texture.Get(),nullptr,&r.target))||FAILED(r.device->CreateShaderResourceView(texture.Get(),nullptr,&r.image)))return false;
    desc.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;desc.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    if(FAILED(r.device->CreateTexture2D(&desc,nullptr,texture.ReleaseAndGetAddressOf()))||FAILED(r.device->CreateDepthStencilView(texture.Get(),nullptr,&r.zbuffer)))return false;
    const unsigned pixel=0xFFFFFFFF;desc.Width=desc.Height=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.Usage=D3D11_USAGE_IMMUTABLE;D3D11_SUBRESOURCE_DATA initial{&pixel,4,0};
    if(FAILED(r.device->CreateTexture2D(&desc,&initial,texture.ReleaseAndGetAddressOf()))||FAILED(r.device->CreateShaderResourceView(texture.Get(),nullptr,&r.white)))return false;
    r.ready=true;return true;
}
inline RR_LOCAL_PREVIEW appearance{};
inline std::filesystem::path AssetRoot(){
    wchar_t overridePath[2048]{};
    if(GetEnvironmentVariableW(L"RR_PREVIEW_ASSETS",overridePath,2048)>0)return overridePath;
    wchar_t module[2048]{};GetModuleFileNameW(nullptr,module,2048);
    auto root=std::filesystem::path(module).parent_path();
    return root/L"assets"/L"character-preview";
}
inline bool ReadFile(const std::filesystem::path& path,std::vector<BYTE>& data){
    std::ifstream file(path,std::ios::binary|std::ios::ate);if(!file)return false;
    const auto size=file.tellg();if(size<0||size>32*1024*1024)return false;
    data.resize(size_t(size));file.seekg(0);return bool(file.read(reinterpret_cast<char*>(data.data()),size));
}
inline bool Load(int hero){
    auto& r=renderer;if(r.hero==hero)return r.loaded;r.hero=hero;r.loaded=false;r.angle=999;r.mesh=Mesh{};
    if(!appearance.valid)return false;
    Mesh mesh;std::vector<unsigned> indices;const auto root=AssetRoot();
    for(int part=0;part<RR_PREVIEW_PARTS;++part){
        const auto& live=appearance.part[part];if(!live.mesh[0])continue;
        std::vector<BYTE> data;if(!ReadFile(root/(std::string(live.mesh)+".rrmesh"),data))return false;
        size_t at=0;auto read=[&](void* out,size_t count){if(at>data.size()||count>data.size()-at)return false;std::memcpy(out,data.data()+at,count);at+=count;return true;};
        struct MeshHeader{char magic[8];unsigned vertices,indices,batches;} header{};
        if(!read(&header,sizeof(header))||std::memcmp(header.magic,"RRPM0001",8)||!header.vertices||header.vertices>200000||!header.indices||header.indices>1000000||header.indices%3||!header.batches||header.batches>4)return false;
        const auto vertexBase=unsigned(mesh.vertices.size()),indexBase=unsigned(indices.size());
        std::vector<LegacyVertex> vertices(header.vertices);std::vector<unsigned> local(header.indices);
        if(!read(vertices.data(),vertices.size()*sizeof(LegacyVertex))||!read(local.data(),local.size()*4))return false;
        bool localOrigin=true;for(const auto& v:vertices)if(std::abs(v.position[1])>.8f)localOrigin=false;
        const float radians=3.14159265359f/180.f;float angles[3];for(int a=0;a<3;++a)angles[a]=live.angles[a]*radians;
        for(const auto& value:vertices){
            Vertex v{};std::memcpy(&v,&value,sizeof(value));
            for(float f:{v.position[0],v.position[1],v.position[2],v.normal[0],v.normal[1],v.normal[2],v.uv[0],v.uv[1]})if(!std::isfinite(f)||std::abs(f)>10000)return false;
            if(localOrigin&&live.placed){
                float position[3],normal[3];for(int row=0;row<3;++row){position[row]=live.placement[row*4+3];normal[row]=0;for(int col=0;col<3;++col){position[row]+=live.placement[row*4+col]*v.position[col];normal[row]+=live.placement[row*4+col]*v.normal[col];}}
                std::copy(position,position+3,v.position);std::copy(normal,normal+3,v.normal);
            }else if(localOrigin&&(part==0||part==3||part==9||part==10)){
                for(int a=0;a<3;++a)v.position[a]*=live.scale[a];
                for(int axis=0;axis<3;++axis){int a=(axis+1)%3,b=(axis+2)%3;float c=std::cos(angles[axis]),s=std::sin(angles[axis]),pa=v.position[a],na=v.normal[a];
                    v.position[a]=pa*c-v.position[b]*s;v.position[b]=pa*s+v.position[b]*c;v.normal[a]=na*c-v.normal[b]*s;v.normal[b]=na*s+v.normal[b]*c;}
                for(int a=0;a<3;++a)v.position[a]+=live.offset[a];
            }
            for(int c=0;c<4;++c)v.tint[c]=std::clamp(live.tint[c],0.f,1.f);
            mesh.vertices.push_back(v);
        }
        for(unsigned index:local){if(index>=header.vertices)return false;indices.push_back(index+vertexBase);}
        for(unsigned b=0;b<header.batches;++b){
            Batch batch{};unsigned range[2];if(!read(range,sizeof(range))||range[0]>header.indices||range[1]>header.indices-range[0]||range[1]%3)return false;
            batch.first=indexBase+range[0];batch.count=range[1];batch.texture=-1;batch.mask=-1;batch.color[0]=batch.color[1]=batch.color[2]=batch.color[3]=1;
            if(live.materials<=0||!live.material[std::min(b,unsigned(live.materials-1))][0])return false;
            std::vector<BYTE> material;
            if(!ReadFile(root/(std::string(live.material[std::min(b,unsigned(live.materials-1))])+".rrmat"),material))return false;
            struct MaterialHeader{char magic[8];unsigned base,mask;float color[4],cutoff;} m{};
            if(material.size()<sizeof(m))return false;std::memcpy(&m,material.data(),sizeof(m));
            if(std::memcmp(m.magic,"RRPT0001",8)||m.base>8*1024*1024||m.mask>8*1024*1024||material.size()!=sizeof(m)+size_t(m.base)+m.mask)return false;
            for(int c=0;c<4;++c){if(!std::isfinite(m.color[c])||m.color[c]<0||m.color[c]>4)return false;batch.color[c]=m.color[c];batch.skin[c]=std::clamp(live.skin[c],0.f,1.f);}
            batch.skin[3]=m.mask?1.f:0.f;
            if(!std::isfinite(m.cutoff))return false;batch.alphaCutoff=std::clamp(m.cutoff,.05f,.95f);
            if(m.base){ComPtr<ID3D11ShaderResourceView> image;if(!Texture(material.data()+sizeof(m),m.base,image))return false;batch.texture=int(mesh.textures.size());mesh.textures.push_back(image);}
            if(m.mask){ComPtr<ID3D11ShaderResourceView> image;if(!Texture(material.data()+sizeof(m)+m.base,m.mask,image))return false;batch.mask=int(mesh.textures.size());mesh.textures.push_back(image);}
            mesh.batches.push_back(batch);
        }
        if(at!=data.size())return false;
    }
    if(mesh.vertices.empty()||indices.empty())return false;
    mesh.low.fill(FLT_MAX);mesh.high.fill(-FLT_MAX);
    for(const auto& v:mesh.vertices)for(int i=0;i<3;++i){mesh.low[i]=std::min(mesh.low[i],v.position[i]);mesh.high[i]=std::max(mesh.high[i],v.position[i]);}
    const int joints[]={5,3,1,0,40,41,42,60,61,62,84,85,86,89,90,91};
    mesh.valid=0xFFFF;for(int i=0;i<16;++i)for(int c=0;c<3;++c)mesh.joints[i][c]=rr_cham_bones[joints[i]].joint[c];
    // Head 2 marks the crown for skinning. Match the ESP display endpoint
    // inside the skull instead of extending the preview line to the crown.
    for(int c=0;c<3;++c){
        const float base=rr_cham_bones[RR_RIG_M_HEAD_1_JNT].joint[c];
        mesh.joints[0][c]=base+(mesh.joints[0][c]-base)*.35f;
    }
    D3D11_BUFFER_DESC desc{};desc.ByteWidth=unsigned(mesh.vertices.size()*sizeof(Vertex));desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_VERTEX_BUFFER;D3D11_SUBRESOURCE_DATA initial{mesh.vertices.data(),0,0};
    if(FAILED(r.device->CreateBuffer(&desc,&initial,&mesh.vb)))return false;
    desc.ByteWidth=unsigned(indices.size()*4);desc.BindFlags=D3D11_BIND_INDEX_BUFFER;initial.pSysMem=indices.data();
    if(FAILED(r.device->CreateBuffer(&desc,&initial,&mesh.ib)))return false;
    r.mesh=std::move(mesh);r.loaded=true;return true;
}
inline std::array<float,3> Turn(const std::array<float,3>& p,const Constants& view){
    const float x=view.c*p[0]+view.s*p[2],z=-view.s*p[0]+view.c*p[2];
    return {x,view.pitchC*p[1]-view.pitchS*z,view.pitchS*p[1]+view.pitchC*z};
}
inline bool Render(float angle,const ModelAppearance& appearance={}){
    auto& r=renderer;if(r.angle==angle&&r.appearance==appearance)return true;
    Constants view{};view.c=std::cos(angle);view.s=std::sin(angle);
    const bool npc=false;const float pitch=0;view.pitchC=std::cos(pitch);view.pitchS=std::sin(pitch);
    float low[3]{FLT_MAX,FLT_MAX,FLT_MAX},high[3]{-FLT_MAX,-FLT_MAX,-FLT_MAX};
    auto fit=[&](const std::array<float,3>& local){const auto p=Turn(local,view);for(int i=0;i<3;++i){low[i]=std::min(low[i],p[i]);high[i]=std::max(high[i],p[i]);}};
    if(npc){for(unsigned i=0;i<8;++i)fit({i&1?r.mesh.high[0]:r.mesh.low[0],i&2?r.mesh.high[1]:r.mesh.low[1],i&4?r.mesh.high[2]:r.mesh.low[2]});}
    else for(const auto& v:r.mesh.vertices)fit({v.position[0],v.position[1],v.position[2]});
    view.halfX=std::max(.01f,(high[0]-low[0])*.51f);view.halfY=std::max(.01f,(high[1]-low[1])*.51f);view.centerX=(low[0]+high[0])*.5f;view.centerY=(low[1]+high[1])*.5f;view.zmin=low[2];view.zrange=std::max(.01f,high[2]-low[2]);
    view.layer[0]=float(appearance.visible);view.layer[1]=float(appearance.invisible);view.layer[2]=appearance.enabled?1.f:0.f;view.layer[3]=ModelAppearance::HiddenFraction*2-1;
    for(unsigned i=0;i<4;++i){view.visibleColor[i]=(&appearance.visibleColor.x)[i];view.hiddenColor[i]=(&appearance.invisibleColor.x)[i];}
    view.finish[0]=appearance.metalness;view.finish[1]=appearance.tint;view.finish[2]=appearance.glow?1.f:0.f;
    ComPtr<ID3DDeviceContextState> previous;r.context->SwapDeviceContextState(r.isolated.Get(),&previous);
    struct Restore {ID3D11DeviceContext1* context;ID3DDeviceContextState* previous;~Restore(){context->ClearState();context->SwapDeviceContextState(previous,nullptr);}} restore{r.context.Get(),previous.Get()};
    const float transparent[4]{};r.context->ClearRenderTargetView(r.target.Get(),transparent);r.context->ClearDepthStencilView(r.zbuffer.Get(),D3D11_CLEAR_DEPTH,1,0);
    ID3D11RenderTargetView* target=r.target.Get();r.context->OMSetRenderTargets(1,&target,r.zbuffer.Get());r.context->OMSetBlendState(r.blend.Get(),nullptr,~0u);r.context->OMSetDepthStencilState(r.depth.Get(),0);
    D3D11_VIEWPORT viewport{0,0,512,768,0,1};r.context->RSSetViewports(1,&viewport);r.context->RSSetState(r.raster.Get());
    r.context->IASetInputLayout(r.input.Get());r.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);unsigned stride=sizeof(Vertex),offset=0;ID3D11Buffer* vb=r.mesh.vb.Get();r.context->IASetVertexBuffers(0,1,&vb,&stride,&offset);r.context->IASetIndexBuffer(r.mesh.ib.Get(),DXGI_FORMAT_R32_UINT,0);
    r.context->VSSetShader(r.vs.Get(),nullptr,0);r.context->PSSetShader(r.ps.Get(),nullptr,0);ID3D11Buffer* cb=r.constants.Get();r.context->VSSetConstantBuffers(0,1,&cb);r.context->PSSetConstantBuffers(0,1,&cb);ID3D11SamplerState* sampler=r.sampler.Get();r.context->PSSetSamplers(0,1,&sampler);
    // Opaque geometry establishes depth before transparent glow shells. Those
    // layers read depth but never overwrite it or cover the model as a slab.
    for(unsigned pass=0;pass<2;++pass)for(const auto& batch:r.mesh.batches){
      if(bool(batch.blend)!=bool(pass))continue;
      r.context->OMSetBlendState(batch.blend==2?r.additive.Get():batch.blend==1?r.translucent.Get():r.blend.Get(),nullptr,~0u);
      r.context->OMSetDepthStencilState(batch.blend?r.readDepth.Get():r.depth.Get(),0);
      std::copy(std::begin(batch.color),std::end(batch.color),view.color);view.unlit=batch.unlit;view.alphaCutoff=batch.alphaCutoff;
      view.blend=float(batch.blend);view.gloss=batch.gloss;view.roughness=batch.roughness;view.emission=batch.emission;
      std::copy(std::begin(batch.skin),std::end(batch.skin),view.skin);
      r.context->UpdateSubresource(r.constants.Get(),0,nullptr,&view,0,0);ID3D11ShaderResourceView* textures[]={batch.texture<0?r.white.Get():r.mesh.textures[batch.texture].Get(),batch.mask<0?r.white.Get():r.mesh.textures[batch.mask].Get()};r.context->PSSetShaderResources(0,2,textures);r.context->DrawIndexed(batch.count,batch.first,0);
    }
    r.projection=view;r.angle=angle;r.appearance=appearance;return true;
}
inline bool Draw(ImDrawList* draw,int hero,float angle,ImVec2 min,ImVec2 max,ImVec2& imageMin,ImVec2& imageMax,std::array<ImVec2,16>& joints,unsigned& valid,ImVec4 glow,float radius,const ModelAppearance& appearance={}){
    valid=0;if(max.x<=min.x||max.y<=min.y||!Initialize()||!Load(hero)||!Render(angle,appearance))return false;
    const auto& r=renderer;const auto& p=r.projection;const float aspect=p.halfX/p.halfY,height=std::min(max.y-min.y,(max.x-min.x)/aspect),width=height*aspect;
    imageMin={(min.x+max.x-width)*.5f,max.y-height};imageMax=imageMin+ImVec2{width,height};
    if(appearance.HiddenSample()){
        const ImVec2 wallMin=imageMin-ImVec2{14,6},wallMax{imageMin.x+width*ModelAppearance::HiddenFraction,imageMax.y+6};
        draw->AddRectFilled(wallMin,wallMax,IM_COL32(66,74,78,75),3);
        draw->AddLine({wallMax.x,wallMin.y},wallMax,IM_COL32(143,154,157,105),1);
    }
    const ImTextureRef texture(reinterpret_cast<ImTextureID>(r.image.Get()));
    if(radius>0&&glow.w>0){glow.w*=.08f;for(int i=0;i<16;++i){const float angle=i*(2*IM_PI/16);const ImVec2 offset{std::cos(angle)*radius,std::sin(angle)*radius};draw->AddImage(texture,imageMin+offset,imageMax+offset,{0,0},{1,1},ImGui::ColorConvertFloat4ToU32(glow));}}
    draw->AddImage(texture,imageMin,imageMax);
    valid=r.mesh.valid;
    for(unsigned i=0;i<16;++i)if(valid&(1u<<i)){const auto v=Turn(r.mesh.joints[i],p);joints[i]=imageMin+ImVec2{((v[0]-p.centerX)/p.halfX*.5f+.5f)*width,(.5f-(v[1]-p.centerY)/p.halfY*.5f)*height};}
    return true;
}
inline bool DrawChams(ImDrawList* draw,int hero,float angle,ImVec2 min,ImVec2 max,ImVec2& imageMin,ImVec2& imageMax,std::array<ImVec2,16>& joints,unsigned& valid,ImVec4 glow,float radius,const ModelAppearance& appearance){
    // Both pages can be queued during a tab transition. Keep their texture
    // targets separate so a Chams refresh cannot recolor the ESP preview.
    std::swap(renderer,chamsRenderer);
    struct Restore {~Restore(){std::swap(renderer,chamsRenderer);}} restore;
    return Draw(draw,hero,angle,min,max,imageMin,imageMax,joints,valid,glow,radius,appearance);
}
}
