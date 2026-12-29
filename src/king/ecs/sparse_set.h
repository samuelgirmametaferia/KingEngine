#pragma once

#include "entity.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace king
{

// Simple sparse-set style container: stable dense storage + entity->index map.
template <typename T>
class SparseSet
{
public:
    bool Has(Entity e) const
    {
        return Find(e) != kNone;
    }

    T* TryGet(Entity e)
    {
        const uint32_t at = Find(e);
        return at == kNone ? nullptr : &mData[at];
    }

    const T* TryGet(Entity e) const
    {
        const uint32_t at = Find(e);
        return at == kNone ? nullptr : &mData[at];
    }

    template <typename... Args>
    T& Emplace(Entity e, Args&&... args)
    {
        Remove(e);
        const size_t idx = mData.size();
        mEntities.push_back(e);
        mData.emplace_back(std::forward<Args>(args)...);
        if (e >= mIndex.size())
            mIndex.resize((size_t)e + 1 + e / 2, kNone);
        mIndex[e] = (uint32_t)idx;
        return mData.back();
    }

    void Remove(Entity e)
    {
        const uint32_t idx = Find(e);
        if (idx == kNone) return;

        size_t last = mData.size() - 1;

        if (idx != last)
        {
            mData[idx] = std::move(mData[last]);
            mEntities[idx] = mEntities[last];
            mIndex[mEntities[idx]] = idx;
        }

        mData.pop_back();
        mEntities.pop_back();
        mIndex[e] = kNone;
    }

    void Clear()
    {
        mData.clear();
        mEntities.clear();
        mIndex.clear();
    }

    size_t Size() const { return mData.size(); }
    const std::vector<Entity>& Entities() const { return mEntities; }
    std::vector<T>& Data() { return mData; }
    const std::vector<T>& Data() const { return mData; }

private:
    static constexpr uint32_t kNone = 0xFFFFFFFFu;
    // Entities are numbered from one upwards, so a plain array is the quickest index.
    uint32_t Find(Entity e) const { return e < mIndex.size() ? mIndex[e] : kNone; }

    std::vector<Entity> mEntities;
    std::vector<T> mData;
    std::vector<uint32_t> mIndex;
};

} // namespace king
