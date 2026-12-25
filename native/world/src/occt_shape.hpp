#pragma once

#include "world.hpp"

#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

namespace world {

gp_Trsf pose_rotation_trsf(const Pose& pose);
gp_Trsf pose_full_trsf_mm(const Pose& pose);

// Builds the exact OCCT B-Rep solid in world-aligned mm relative to origin_mm_out
// (the same frame used by compile_geometry and BRepGProp).
// If world_placed is true, the returned shape is translated into absolute world mm
// (suitable for STEP/glTF/STL assembly export).
TopoDS_Shape build_part_shape_occt(const Part& part, Vec3& origin_mm_out, bool world_placed = false);

// Serializes / deserializes lossless OCCT ASCII B-Rep via RFC 4648 Base64.
std::string serialize_shape_brep_base64(const TopoDS_Shape& shape);
TopoDS_Shape deserialize_shape_brep_base64(std::string_view encoded, const std::string& field);

}  // namespace world
