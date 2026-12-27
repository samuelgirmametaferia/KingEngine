// Plants and furniture converted from scanned models (see tools/convert_model.py).
#pragma once

#include "geom.h"

#include <string>
#include <vector>

namespace king::campus
{

enum ModelSlot { kModelWood, kModelIron, kModelLeaf, kModelBark, kModelGlass, kModelPlain, kModelTrunk, kModelCard };

struct ModelPart
{
    int slot = 0;
    V3 colour; // averaged from the scan, linear
    MeshData mesh;
};

// levels[0] is the most detailed. Every level lists its parts in the same order.
struct Model
{
    std::vector<std::vector<ModelPart>> levels;
};

// False if the file is missing or damaged.
bool LoadModel(const std::string& path, Model& out);

} // namespace king::campus
