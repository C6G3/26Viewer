#pragma once

#include "viewer/core/Mesh.hpp"

namespace viewer::mesh {

struct GlbOptions {
    /// Also write the lower detail levels, the shadow hull and the collision
    /// shapes, under root nodes of their own ("LOD1", "Shadow", "Collision").
    bool everything = false;
};

/// The model as a binary glTF 2.0 file (.glb), which Blender and most 3D
/// programs open without an add-on. Unlike .obj it keeps how the model is built:
/// the tree of named nodes with the place (pivot) of each, every part's material
/// ("vehicle_paint_0", with its effect, textures and settings as extras, which
/// Blender shows as custom properties), both sets of texture coordinates, and
/// the colour textures. The model faces +z with y up, as glTF asks for; Blender
/// turns that into facing -y with z up.
///
/// Bone weights aren't written (the model is in its rest pose), and vertex
/// colours go into an attribute called "_COLOR": games keep baked light and
/// masks in them, which other programs would multiply into the colour.
[[nodiscard]] Result<ByteBuffer> toGlb(const Mesh& mesh, const GlbOptions& options = {});

/// Reads a binary glTF 2.0 file: every triangle of its scene in the pose the nodes give it, the tree of nodes, and
/// materials with their colour pictures (.png and .jpg). y is up, right-handed. What can't be shown is said in
/// Mesh::notes: pictures of other kinds, lines and points. Compressed geometry (Draco, meshopt) isn't read.
///
/// What bones move is stored where it is at rest, and the place of its own node doesn't count. A program that knows nothing of
/// bones puts it there all the same: `ignoresBones` does that, too.
[[nodiscard]] Result<Mesh> fromGlb(ByteSpan file, bool ignoresBones = false);

/// A picture file (.png, .jpg…) that is stored in a .glb.
struct GlbPicture {
    std::string name;
    ByteBuffer file;
};
[[nodiscard]] Result<std::vector<GlbPicture>> glbPictures(ByteSpan file);
/// The .glb with a whole .png or .jpg file in the place of picture `index` of glbPictures(). The model stays as it is.
[[nodiscard]] Result<ByteBuffer> replaceGlbPicture(ByteSpan file, std::size_t index, ByteSpan picture);

} // namespace viewer::mesh
