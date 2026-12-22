#pragma once
#include <vector>
#include <iterator>
#include "assets/robrun_brand_svg.h"
#include "nanosvg/nanosvg.h"
#include "nanosvg/nanosvgrast.h"

namespace RobRunUI::Brand {
inline constexpr unsigned Width=432,Height=144;
// RobRun wordmark, rasterized once for the menu and watermark backends.
inline const std::vector<unsigned char>& Pixels(){
    static const auto pixels=[] {
        std::vector<char> svg(std::begin(RobRunUI::BrandSource::Svg),std::end(RobRunUI::BrandSource::Svg));
        std::vector<unsigned char> result;
        auto* image=nsvgParse(svg.data(),"px",96);auto* raster=nsvgCreateRasterizer();
        if(image&&raster){result.resize(Width*Height*4);nsvgRasterize(raster,image,0,0,4,result.data(),Width,Height,Width*4);}
        if(image)nsvgDelete(image);if(raster)nsvgDeleteRasterizer(raster);
        return result;
    }();
    return pixels;
}
}
