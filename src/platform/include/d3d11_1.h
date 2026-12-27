#pragma once

#include "d3d11.h"

// GPU debug markers; QueryInterface reports them as unsupported.
struct ID3DUserDefinedAnnotation : IUnknown
{
    virtual int BeginEvent(LPCWSTR name) = 0;
    virtual int EndEvent() = 0;
};
