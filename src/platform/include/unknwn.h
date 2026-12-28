#pragma once

#include "windows.h"

#include <atomic>

using REFIID = const GUID&;

// Interface ids are only passed through by the engine, never compared.
#define __uuidof(type) (GUID{})

struct IUnknown
{
    virtual HRESULT QueryInterface(REFIID, void** out)
    {
        if (out)
            *out = nullptr;
        return E_NOINTERFACE;
    }
    virtual ULONG AddRef() { return ++mRefs; }
    virtual ULONG Release()
    {
        const ULONG left = --mRefs;
        if (left == 0)
            delete this;
        return left;
    }

protected:
    virtual ~IUnknown() = default;

private:
    std::atomic<ULONG> mRefs{ 1 };
};
