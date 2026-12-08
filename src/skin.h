// The four-weights-per-vertex skinning the retail block cannot express.
//
// The retail skin block gives a vertex one joint and, optionally, its blend
// with that joint's parent: two weights. The addon keeps the retail block as
// the game reads it and appends the remaining painted influences in "4EXT"
// (ext4.h). This code puts those influences back at draw time.
//
// At load time the extended influences are attached to the lod's SMeshDef, so
// every copy of a model that shares the def shares them too. After the engine
// has skinned a lod with its own two weights, the vertices that carry extra
// influences are computed again from all of them.

#pragma once

namespace m4w {

// image_file_name points at LS3DF's ImageFileName global: the .4ds file being
// loaded when a frame's LoadImage runs.
void SkinInstall(const char **image_file_name);

// Called after I3D_singlemesh::LoadImage.
void SkinAttach(void *singlemesh);

// Called after I3D_singlemesh::UpdateLodVertices.
void SkinAfterUpdate(void *singlemesh, int lod_index);

void SkinShutdown();

} // namespace m4w
