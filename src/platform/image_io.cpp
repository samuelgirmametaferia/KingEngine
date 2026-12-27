#include "image_io.h"

#include "png_write.h"

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <cstdlib>
#endif

namespace king::platform
{

#if defined(__APPLE__)

namespace
{
CFURLRef FileUrl(const std::string& path)
{
    return CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8*>(path.data()), (CFIndex)path.size(), false);
}
} // namespace

bool DecodeImage(const std::string& path, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height)
{
    CFURLRef url = FileUrl(path);
    CGImageSourceRef source = url ? CGImageSourceCreateWithURL(url, nullptr) : nullptr;
    CGImageRef image = source ? CGImageSourceCreateImageAtIndex(source, 0, nullptr) : nullptr;
    bool ok = false;
    if (image)
    {
        width = (uint32_t)CGImageGetWidth(image);
        height = (uint32_t)CGImageGetHeight(image);
        rgba.assign((size_t)width * height * 4, 0);
        // Draw in the image's own colour space where possible, so data maps
        // (normals, roughness) arrive with their stored values.
        CGColorSpaceRef own = CGImageGetColorSpace(image);
        CGColorSpaceRef space = own && CGColorSpaceGetModel(own) == kCGColorSpaceModelRGB ? CGColorSpaceRetain(own)
                                                                                           : CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef context = CGBitmapContextCreate(rgba.data(), width, height, 8, (size_t)width * 4, space,
                                                     (uint32_t)kCGImageAlphaPremultipliedLast | (uint32_t)kCGBitmapByteOrder32Big);
        if (context)
        {
            CGContextDrawImage(context, CGRectMake(0, 0, width, height), image);
            CGContextRelease(context);
            ok = true;
        }
        CGColorSpaceRelease(space);
        CGImageRelease(image);
    }
    if (source) CFRelease(source);
    if (url) CFRelease(url);
    return ok;
}

bool SavePng(const std::string& path, const uint8_t* rgba, int width, int height)
{
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef data = CGDataProviderCreateWithData(nullptr, rgba, (size_t)width * height * 4, nullptr);
    CGImageRef image = CGImageCreate(width, height, 8, 32, (size_t)width * 4, space,
                                     (uint32_t)kCGImageAlphaNoneSkipLast | (uint32_t)kCGBitmapByteOrder32Big, data, nullptr, false,
                                     kCGRenderingIntentDefault);
    CFURLRef url = FileUrl(path);
    CGImageDestinationRef out = url && image ? CGImageDestinationCreateWithURL(url, CFSTR("public.png"), 1, nullptr) : nullptr;
    bool ok = false;
    if (out)
    {
        CGImageDestinationAddImage(out, image, nullptr);
        ok = CGImageDestinationFinalize(out);
        CFRelease(out);
    }
    if (url) CFRelease(url);
    CGImageRelease(image);
    CGDataProviderRelease(data);
    CGColorSpaceRelease(space);
    return ok;
}

#else

bool DecodeImage(const std::string& path, std::vector<uint8_t>& rgba, uint32_t& width, uint32_t& height)
{
#if defined(__EMSCRIPTEN__)
    int w = 0, h = 0;
    char* pixels = emscripten_get_preloaded_image_data(path.c_str(), &w, &h);
    if (!pixels)
        return false;
    width = (uint32_t)w;
    height = (uint32_t)h;
    rgba.assign(pixels, pixels + (size_t)w * h * 4);
    std::free(pixels);
    return true;
#else
    (void)path, (void)rgba, (void)width, (void)height;
    return false;
#endif
}

bool SavePng(const std::string& path, const uint8_t* rgba, int width, int height)
{
    return WritePng(path, rgba, width, height);
}

#endif

} // namespace king::platform
