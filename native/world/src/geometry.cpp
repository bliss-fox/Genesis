#include "world.hpp"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace world {
namespace {

// Build and integrate near the part to avoid subtracting large moments about
// the world origin when recovering the centroidal tensor.
Vec3 sketch_origin_mm(const Outline& outline) {
    if (outline.empty()) throw std::runtime_error("outline_mm requires at least three vertices");
    Vec3 origin{};
    for (int axis = 0; axis < 2; ++axis) {
        const auto [lo, hi] = std::ranges::minmax_element(
            outline, {}, [axis](const auto& point) { return point[axis]; });
        origin[axis] = std::midpoint((*lo)[axis], (*hi)[axis]);
    }
    return origin;
}

// Bound the area swept if each edge's endpoints move by at most (ux, uy).
// The product term covers variation in the edge vector during the move.
double swept_area_mm2(const Outline& loop, const Vec3& origin_mm) {
    double ux = 0, uy = 0, span_x = 0, span_y = 0;
    auto previous = loop.back();
    for (const auto& point : loop) {
        const auto [x, y] = point;
        ux = std::max(ux, localization_error_mm(x, x - origin_mm[0]));
        uy = std::max(uy, localization_error_mm(y, y - origin_mm[1]));
        span_x += std::abs(x - previous[0]);
        span_y += std::abs(y - previous[1]);
        previous = point;
    }
    return ux * span_y + uy * span_x + 2 * loop.size() * ux * uy;
}

// Through cuts preserve the midplane. Bound the change of first moment
// about the measured COM by swept area times the furthest possible radius.
double com_input_error_m(const Part& part, const Vec3& origin_mm, const GProp_GProps& props) {
    double swept = swept_area_mm2(part.outline_mm, origin_mm);
    for (const auto& cut : part.cuts_mm) swept += swept_area_mm2(cut, origin_mm);
    const double area = props.Mass() / part.thickness_mm;
    if (!(area > swept)) return std::numeric_limits<double>::infinity();

    const auto center = props.CentreOfMass();
    double radius = 0;
    for (const auto& [x, y] : part.outline_mm) {
        const double lx = x - origin_mm[0], ly = y - origin_mm[1];
        radius = std::max(radius, std::hypot(std::abs(lx - center.X()) + localization_error_mm(x, lx),
                                             std::abs(ly - center.Y()) + localization_error_mm(y, ly)));
    }
    return 1e-3 * radius * (swept / (area - swept));
}

TopoDS_Shape extrude(const Outline& points, const Vec3& origin_mm,
                     double thickness, const std::string& field) {
    auto count = points.size();
    if (count && points.front() == points.back()) --count;
    if (count < 3) throw std::runtime_error(field + " requires at least three vertices");

    BRepBuilderAPI_MakePolygon polygon;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& [x, y] = points[i];
        polygon.Add(gp_Pnt(x - origin_mm[0], y - origin_mm[1], -thickness / 2));
        if (i && !polygon.Added()) throw std::runtime_error(field + " has a degenerate edge");
    }
    polygon.Close();
    if (!polygon.IsDone() || !polygon.Added()) throw std::runtime_error(field + " cannot close");
    BRepBuilderAPI_MakeFace face(polygon.Wire(), true);
    if (!face.IsDone() || !BRepCheck_Analyzer(face.Face()).IsValid())
        throw std::runtime_error(field + " is degenerate or self-intersecting");

    BRepPrimAPI_MakePrism prism(face.Face(), gp_Vec(0, 0, thickness));
    if (!prism.IsDone() || !BRepCheck_Analyzer(prism.Shape()).IsValid())
        throw std::runtime_error(field + " extrusion failed");
    return prism.Shape();
}

GProp_GProps measure(const TopoDS_Shape& shape, const std::string& field) {
    TopExp_Explorer solids(shape, TopAbs_SOLID);
    if (!solids.More()) throw std::runtime_error(field + " leaves no solid");
    solids.Next();
    if (solids.More()) throw std::runtime_error(field + " splits the part into multiple solids");

    GProp_GProps props;
    // Integrate the closed B-Rep directly, with no triangulation.
    BRepGProp::VolumeProperties(shape, props, true, false, false);
    if (!std::isfinite(props.Mass()) || props.Mass() <= 0)
        throw std::runtime_error(field + " has invalid volume");
    return props;
}

// Per-face nodes keep the sharp sides of extrusions separate. Apply OCCT's
// locations before exporting outward CCW triangles in the sketch's local mm.
Mesh triangulate(const TopoDS_Shape& solid) {
    BRepMesh_IncrementalMesh mesher(solid, 0.01, false, 0.25, false);
    if (!mesher.IsDone()) throw std::runtime_error("OCCT display meshing failed");
    Mesh mesh;
    for (TopExp_Explorer faces(solid, TopAbs_FACE); faces.More(); faces.Next()) {
        const auto& face = TopoDS::Face(faces.Current());
        TopLoc_Location location;
        const auto& poly = BRep_Tool::Triangulation(face, location);
        if (poly.IsNull() || !poly->NbTriangles()) throw std::runtime_error("missing OCCT face mesh");
        const auto base = mesh.vertices_mm.size();
        if (base + poly->NbNodes() > UINT32_MAX) throw std::runtime_error("mesh index overflow");
        const auto& transform = location.Transformation();
        for (int i = 1; i <= poly->NbNodes(); ++i) {
            const auto p = poly->Node(i).Transformed(transform);
            mesh.vertices_mm.push_back({p.X(), p.Y(), p.Z()});
        }
        for (int i = 1; i <= poly->NbTriangles(); ++i) {
            int a, b, c;
            poly->Triangle(i).Get(a, b, c);
            if ((face.Orientation() == TopAbs_REVERSED) != transform.IsNegative()) std::swap(b, c);
            for (int index : {a, b, c})
                mesh.indices.push_back(static_cast<std::uint32_t>(base + index - 1));
        }
    }
    if (mesh.indices.empty()) throw std::runtime_error("empty OCCT display mesh");
    return mesh;
}

MassProperties to_si(const GProp_GProps& props, double density) {
    // OCCT returns mm^3 and the centroidal tensor in mm^5 at unit density.
    const double kg_per_mm3 = density * 1e-9;
    MassProperties result{};
    result.mass_kg = props.Mass() * kg_per_mm3;
    if (!std::isfinite(result.mass_kg) || result.mass_kg <= 0)
        throw std::runtime_error("invalid part mass");
    const auto center = props.CentreOfMass();
    const auto inertia = props.MatrixOfInertia() * (kg_per_mm3 * 1e-6);
    for (int i = 0; i < 3; ++i) {
        result.com_m[i] = center.Coord(i + 1) * 1e-3;
        if (!std::isfinite(result.com_m[i])) throw std::runtime_error("invalid center of mass");
        for (int j = 0; j < 3; ++j) {
            const double value = inertia(i + 1, j + 1);
            if (!std::isfinite(value)) throw std::runtime_error("nonfinite inertia");
            result.inertia_kg_m2[i][j] = value;
        }
    }
    if (!(inertia(1, 1) > 0 && inertia(1, 1) * inertia(2, 2) > inertia(1, 2) * inertia(2, 1)
          && inertia.Determinant() > 0))
        throw std::runtime_error("part inertia is not positive definite");
    return result;
}

}  // namespace

MassProperties compile_geometry(const Part& part, Mesh* mesh) {
    std::string field = "outline_mm";
    try {
        const auto origin_mm = sketch_origin_mm(part.outline_mm);
        auto shape = extrude(part.outline_mm, origin_mm, part.thickness_mm, field);
        auto props = measure(shape, field);
        for (std::size_t i = 0; i < part.cuts_mm.size(); ++i) {
            field = "cuts_mm[" + std::to_string(i) + "]";
            auto tool = extrude(part.cuts_mm[i], origin_mm, part.thickness_mm, field);
            BRepAlgoAPI_Cut cut(shape, tool);
            if (!cut.IsDone() || cut.Shape().IsNull() || !BRepCheck_Analyzer(cut.Shape()).IsValid())
                throw std::runtime_error(field + " boolean subtraction failed");
            shape = cut.Shape();
            const double previous = props.Mass();
            props = measure(shape, field);
            // Touching a boundary can change topology without removing any material.
            if (previous - props.Mass() <= 64 * std::numeric_limits<double>::epsilon() * previous)
                throw std::runtime_error(field + " removes no measurable volume");
        }
        auto result = to_si(props, part.density_kg_m3);
        result.origin_mm = origin_mm;
        result.com_input_error_m = com_input_error_m(part, origin_mm, props);
        if (mesh) *mesh = triangulate(shape);
        return result;
    } catch (const Standard_Failure& error) {
        std::ostringstream message;
        message << field << " OCCT failure: ";
        error.Print(message);
        throw std::runtime_error(message.str());
    }
}

}  // namespace world
