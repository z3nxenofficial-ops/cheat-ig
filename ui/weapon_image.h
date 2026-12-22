#pragma once
#include <windows.h>
#include <wrl/client.h>
#include <wincodec.h>
#include <vector>
#include "../rr_module.h"
#include "../rr_weapon_atlas.h"

#pragma comment(lib, "windowscodecs.lib")

namespace RobRunUI::Weapon {
// Straight RGBA pixels shared by both backends; decode the owning EXE/DLL once.
inline const std::vector<unsigned char>& Pixels(){
    static const auto pixels=[] {
        std::vector<unsigned char> result;
        struct Apartment {
            HRESULT status=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
            ~Apartment(){if(SUCCEEDED(status))CoUninitialize();}
        } apartment;
        if(FAILED(apartment.status)&&apartment.status!=RPC_E_CHANGED_MODE)return result;
        HMODULE module=rr_own_module();if(!module)return result;
        HRSRC resource=FindResourceW(module,MAKEINTRESOURCEW(204),MAKEINTRESOURCEW(10));
        if(!resource)return result;
        DWORD bytes=SizeofResource(module,resource);
        HGLOBAL loaded=LoadResource(module,resource);
        auto* source=static_cast<BYTE*>(loaded?LockResource(loaded):nullptr);
        if(!source||!bytes)return result;
        using Microsoft::WRL::ComPtr;
        ComPtr<IWICImagingFactory> factory;ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converter;
        if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||
           FAILED(factory->CreateStream(&stream))||FAILED(stream->InitializeFromMemory(source,bytes))||
           FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder))||
           FAILED(decoder->GetFrame(0,&frame)))return result;
        UINT width=0,height=0;
        if(FAILED(frame->GetSize(&width,&height))||width!=RR_WEAPON_ATLAS_WIDTH||height!=RR_WEAPON_ATLAS_HEIGHT||
           FAILED(factory->CreateFormatConverter(&converter))||
           FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
                                        nullptr,0,WICBitmapPaletteTypeCustom)))return result;
        result.resize(static_cast<size_t>(width)*height*4);
        if(FAILED(converter->CopyPixels(nullptr,width*4,static_cast<UINT>(result.size()),result.data())))result.clear();
        return result;
    }();
    return pixels;
}
}
