#include "occt_shape.hpp"
#include "world.hpp"

#include <Bnd_Box.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GProp_GProps.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax3.hxx>
#include <gp_Circ.hxx>
#include <gp_Dir.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace world {
namespace {

using Clock = std::chrono::steady_clock;

std::size_t open_vertex_count(const Outline& points) {
    auto count = points.size();
    if (count && points.front() == points.back()) --count;
    return count;
}

double point_to_segment_distance(double px, double py, double ax, double ay, double bx, double by) {
    const double dx = bx - ax, dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    if (!(len2 > 0)) return std::hypot(px - ax, py - ay);
    const double t = std::clamp(((px - ax) * dx + (py - ay) * dy) / len2, 0.0, 1.0);
    return std::hypot(px - (ax + t * dx), py - (ay + t * dy));
}

bool segments_intersect_or_touch(double ax, double ay, double bx, double by,
                                 double cx, double cy, double dx, double dy,
                                 double tol) {
    if (std::max(ax, bx) + tol < std::min(cx, dx) || std::max(cx, dx) + tol < std::min(ax, bx) ||
        std::max(ay, by) + tol < std::min(cy, dy) || std::max(cy, dy) + tol < std::min(ay, by))
        return false;
    if (point_to_segment_distance(ax, ay, cx, cy, dx, dy) <= tol ||
        point_to_segment_distance(bx, by, cx, cy, dx, dy) <= tol ||
        point_to_segment_distance(cx, cy, ax, ay, bx, by) <= tol ||
        point_to_segment_distance(dx, dy, ax, ay, bx, by) <= tol)
        return true;
    auto orient = [](double ux, double uy, double vx, double vy, double wx, double wy) {
        return (vx - ux) * (wy - uy) - (vy - uy) * (wx - ux);
    };
    const double o1 = orient(ax, ay, bx, by, cx, cy);
    const double o2 = orient(ax, ay, bx, by, dx, dy);
    const double o3 = orient(cx, cy, dx, dy, ax, ay);
    const double o4 = orient(cx, cy, dx, dy, bx, by);
    return ((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0)) &&
           ((o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0));
}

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

TopoDS_Shape extrude_at_z(const Outline& points, const Vec3& origin_mm,
                          double z_start, double height, const std::string& field) {
    if (!std::isfinite(height) || height < min_thickness_mm)
        throw std::invalid_argument(field + " thickness_mm is below numerical resolution");
    validate_simple_polygon(points, origin_mm, field);
    const auto count = open_vertex_count(points);

    BRepBuilderAPI_MakePolygon polygon;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& [x, y] = points[i];
        polygon.Add(gp_Pnt(x - origin_mm[0], y - origin_mm[1], z_start));
        if (i && !polygon.Added()) throw std::runtime_error(field + " has a degenerate edge");
    }
    polygon.Close();
    if (!polygon.IsDone() || !polygon.Added()) throw std::runtime_error(field + " cannot close");
    BRepBuilderAPI_MakeFace face(polygon.Wire(), true);
    if (!face.IsDone() || !BRepCheck_Analyzer(face.Face()).IsValid())
        throw std::runtime_error(field + " is degenerate or self-intersecting");

    BRepPrimAPI_MakePrism prism(face.Face(), gp_Vec(0, 0, height));
    if (!prism.IsDone() || !BRepCheck_Analyzer(prism.Shape()).IsValid())
        throw std::runtime_error(field + " extrusion failed");
    return prism.Shape();
}

TopoDS_Shape extrude(const Outline& points, const Vec3& origin_mm,
                     double thickness, const std::string& field) {
    return extrude_at_z(points, origin_mm, -thickness / 2.0, thickness, field);
}

TopoDS_Shape extrude_circle(const std::array<double, 2>& center_mm, double radius_mm,
                            const Vec3& origin_mm, double z_start, double height,
                            const std::string& field) {
    if (!std::isfinite(radius_mm) || radius_mm < min_edge_length_mm)
        throw std::invalid_argument(field + " radius_mm must be positive");
    if (!std::isfinite(height) || height < min_thickness_mm)
        throw std::invalid_argument(field + " height is below numerical resolution");
    const gp_Ax2 ax(gp_Pnt(center_mm[0] - origin_mm[0], center_mm[1] - origin_mm[1], z_start),
                    gp_Dir(0.0, 0.0, 1.0));
    BRepPrimAPI_MakeCylinder cyl(ax, radius_mm, height);
    cyl.Build();
    if (!cyl.IsDone() || !BRepCheck_Analyzer(cyl.Shape()).IsValid())
        throw std::runtime_error(field + " cylinder build failed");
    return cyl.Shape();
}

TopoDS_Shape extrude_slot(const std::array<double, 2>& start_mm, const std::array<double, 2>& end_mm,
                          double width_mm, const Vec3& origin_mm, double z_start, double height,
                          const std::string& field) {
    if (!std::isfinite(width_mm) || width_mm < 2.0 * min_edge_length_mm)
        throw std::invalid_argument(field + " width_mm must be positive");
    if (!std::isfinite(height) || height < min_thickness_mm)
        throw std::invalid_argument(field + " height is below numerical resolution");
    const double dx = end_mm[0] - start_mm[0];
    const double dy = end_mm[1] - start_mm[1];
    const double len = std::hypot(dx, dy);
    if (!std::isfinite(len) || len < min_edge_length_mm)
        throw std::invalid_argument(field + " start_mm and end_mm must be distinct");
    const double r = width_mm * 0.5;
    const double ux = dx / len, uy = dy / len;
    const double nx = -uy, ny = ux;
    const double sx = start_mm[0] - origin_mm[0], sy = start_mm[1] - origin_mm[1];
    const double ex = end_mm[0] - origin_mm[0], ey = end_mm[1] - origin_mm[1];

    const gp_Pnt p0(sx - r * nx, sy - r * ny, z_start);
    const gp_Pnt p1(ex - r * nx, ey - r * ny, z_start);
    const gp_Pnt p1m(ex + r * ux, ey + r * uy, z_start);
    const gp_Pnt p2(ex + r * nx, ey + r * ny, z_start);
    const gp_Pnt p3(sx + r * nx, sy + r * ny, z_start);
    const gp_Pnt p3m(sx - r * ux, sy - r * uy, z_start);

    GC_MakeArcOfCircle arc1(p1, p1m, p2);
    GC_MakeArcOfCircle arc2(p3, p3m, p0);
    if (!arc1.IsDone() || !arc2.IsDone())
        throw std::runtime_error(field + " obround arc construction failed");

    BRepBuilderAPI_MakeWire wire;
    wire.Add(BRepBuilderAPI_MakeEdge(p0, p1).Edge());
    wire.Add(BRepBuilderAPI_MakeEdge(arc1.Value()).Edge());
    wire.Add(BRepBuilderAPI_MakeEdge(p2, p3).Edge());
    wire.Add(BRepBuilderAPI_MakeEdge(arc2.Value()).Edge());
    if (!wire.IsDone()) throw std::runtime_error(field + " slot wire failed");

    BRepBuilderAPI_MakeFace face(wire.Wire(), true);
    if (!face.IsDone() || !BRepCheck_Analyzer(face.Face()).IsValid())
        throw std::runtime_error(field + " slot face is invalid");
    BRepPrimAPI_MakePrism prism(face.Face(), gp_Vec(0, 0, height));
    if (!prism.IsDone() || !BRepCheck_Analyzer(prism.Shape()).IsValid())
        throw std::runtime_error(field + " slot extrusion failed");
    return prism.Shape();
}

TopoDS_Shape extrude_sketch(const std::vector<SketchSegment>& segs, const Vec3& origin_mm,
                            double z_start, double height, const std::string& field) {
    if (segs.size() < 2)
        throw std::invalid_argument(field + " sketch requires at least 2 closed segments");
    if (!std::isfinite(height) || height < min_thickness_mm)
        throw std::invalid_argument(field + " thickness_mm is below numerical resolution");
    BRepBuilderAPI_MakeWire wire;
    for (std::size_t i = 0; i < segs.size(); ++i) {
        const auto& s = segs[i];
        const auto& next = segs[(i + 1) % segs.size()];
        const double gap = std::hypot(s.end_mm[0] - next.start_mm[0], s.end_mm[1] - next.start_mm[1]);
        if (!std::isfinite(gap) || gap > 1e-5)
            throw std::invalid_argument(field + " sketch segments are not continuously closed");
        const gp_Pnt p0(s.start_mm[0] - origin_mm[0], s.start_mm[1] - origin_mm[1], z_start);
        const gp_Pnt p1(s.end_mm[0] - origin_mm[0], s.end_mm[1] - origin_mm[1], z_start);
        if (p0.Distance(p1) < min_edge_length_mm)
            throw std::invalid_argument(field + " sketch segment is degenerate");
        if (s.type == "line") {
            wire.Add(BRepBuilderAPI_MakeEdge(p0, p1).Edge());
        } else if (s.type == "arc") {
            if (!s.mid_mm.has_value())
                throw std::invalid_argument(field + " arc segment requires mid_mm");
            const gp_Pnt pm((*s.mid_mm)[0] - origin_mm[0], (*s.mid_mm)[1] - origin_mm[1], z_start);
            GC_MakeArcOfCircle arc(p0, pm, p1);
            if (!arc.IsDone())
                throw std::invalid_argument(field + " arc points are collinear or degenerate");
            wire.Add(BRepBuilderAPI_MakeEdge(arc.Value()).Edge());
        } else {
            throw std::invalid_argument(field + " unsupported sketch segment type: " + s.type);
        }
    }
    if (!wire.IsDone() || !wire.Wire().Closed())
        throw std::runtime_error(field + " sketch wire failed to close");
    BRepBuilderAPI_MakeFace face(wire.Wire(), true);
    if (!face.IsDone() || !BRepCheck_Analyzer(face.Face()).IsValid())
        throw std::runtime_error(field + " sketch face is degenerate or self-intersecting");
    BRepPrimAPI_MakePrism prism(face.Face(), gp_Vec(0, 0, height));
    if (!prism.IsDone() || !BRepCheck_Analyzer(prism.Shape()).IsValid())
        throw std::runtime_error(field + " sketch extrusion failed");
    return prism.Shape();
}

Vec3 profile_origin_mm(const Part& part) {
    if (part.brep_data.has_value()) return {0.0, 0.0, 0.0};
    if (part.profile.type.empty() || part.profile.type == "polygon") {
        const auto& pts = part.profile.type == "polygon" ? part.profile.points_mm : part.outline_mm;
        return sketch_origin_mm(pts);
    }
    if (part.profile.type == "circle") {
        return {part.profile.center_mm[0], part.profile.center_mm[1], 0.0};
    }
    if (part.profile.type == "slot") {
        return {0.5 * (part.profile.start_mm[0] + part.profile.end_mm[0]),
                0.5 * (part.profile.start_mm[1] + part.profile.end_mm[1]),
                0.0};
    }
    if (part.profile.type == "sketch") {
        double min_x = std::numeric_limits<double>::infinity(), max_x = -min_x;
        double min_y = min_x, max_y = max_x;
        for (const auto& s : part.profile.segments) {
            for (const auto& p : {s.start_mm, s.end_mm}) {
                min_x = std::min(min_x, p[0]); max_x = std::max(max_x, p[0]);
                min_y = std::min(min_y, p[1]); max_y = std::max(max_y, p[1]);
            }
            if (s.mid_mm.has_value()) {
                min_x = std::min(min_x, (*s.mid_mm)[0]); max_x = std::max(max_x, (*s.mid_mm)[0]);
                min_y = std::min(min_y, (*s.mid_mm)[1]); max_y = std::max(max_y, (*s.mid_mm)[1]);
            }
        }
        return {0.5 * (min_x + max_x), 0.5 * (min_y + max_y), 0.0};
    }
    throw std::invalid_argument("unsupported profile.type: " + part.profile.type);
}

void compute_shape_z_bounds(const TopoDS_Shape& shape, double& zmin, double& zmax) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    if (box.IsVoid()) throw std::runtime_error("shape bounding box is void");
    double xmin, ymin, xmax, ymax;
    box.Get(xmin, ymin, zmin, xmax, ymax, zmax);
}

bool edge_matches_selector(const TopoDS_Edge& edge, const std::string& selector,
                           double zmin, double zmax) {
    if (selector.empty() || selector == "all") return true;
    Bnd_Box box;
    BRepBndLib::AddOptimal(edge, box, false, false);
    if (box.IsVoid()) return false;
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    const double span_z = z1 - z0;
    const double span_xy = std::hypot(x1 - x0, y1 - y0);
    const double tol = std::max(1e-4, 1e-4 * (zmax - zmin));
    if (selector == "top") {
        return std::abs(z0 - zmax) <= tol && std::abs(z1 - zmax) <= tol;
    }
    if (selector == "bottom") {
        return std::abs(z0 - zmin) <= tol && std::abs(z1 - zmin) <= tol;
    }
    if (selector == "vertical") {
        return span_z > tol && span_xy <= tol;
    }
    throw std::invalid_argument("unsupported edge selector: " + selector);
}

GProp_GProps measure(const TopoDS_Shape& shape, const std::string& field);

TopoDS_Shape apply_feature(const TopoDS_Shape& base_shape, GProp_GProps& props,
                           const FeatureSpec& feat, const Vec3& local_origin_mm,
                           const std::string& field) {
    double zmin = 0.0, zmax = 0.0;
    compute_shape_z_bounds(base_shape, zmin, zmax);
    const double span_z = zmax - zmin;
    if (span_z < min_thickness_mm)
        throw std::runtime_error(field + " target solid has degenerate Z span");

    auto compute_cut_z = [&](double& z_start, double& cut_h) {
        const double margin = std::max(0.5, span_z * 0.1);
        if (!feat.depth_mm.has_value()) {
            z_start = zmin - margin;
            cut_h = span_z + 2.0 * margin;
            return;
        }
        const double d = *feat.depth_mm;
        if (!std::isfinite(d) || d < min_thickness_mm)
            throw std::invalid_argument(field + " depth_mm must be positive");
        if (d >= span_z - 1e-9) {
            z_start = zmin - margin;
            cut_h = span_z + 2.0 * margin;
            return;
        }
        if (feat.face == "top" || feat.face.empty()) {
            z_start = zmax - d;
            cut_h = d + margin;
        } else if (feat.face == "bottom") {
            z_start = zmin - margin;
            cut_h = d + margin;
        } else {
            throw std::invalid_argument(field + " face must be top or bottom");
        }
    };

    const double prev_vol = props.Mass();
    TopoDS_Shape result;
    if (feat.type == "hole" || feat.type == "slot_cut" || feat.type == "pocket") {
        double z_start = 0.0, cut_h = 0.0;
        compute_cut_z(z_start, cut_h);
        TopoDS_Shape tool;
        if (feat.type == "hole") {
            tool = extrude_circle(feat.center_mm, feat.radius_mm, local_origin_mm, z_start, cut_h, field);
        } else if (feat.type == "slot_cut") {
            tool = extrude_slot(feat.start_mm, feat.end_mm, feat.width_mm, local_origin_mm, z_start, cut_h, field);
        } else {
            tool = extrude_at_z(feat.outline_mm, local_origin_mm, z_start, cut_h, field);
        }
        BRepAlgoAPI_Cut cut(base_shape, tool);
        if (!cut.IsDone() || cut.Shape().IsNull() || !BRepCheck_Analyzer(cut.Shape()).IsValid())
            throw std::runtime_error(field + " boolean cut failed");
        result = cut.Shape();
    } else if (feat.type == "fillet") {
        if (!std::isfinite(feat.radius_mm) || feat.radius_mm < min_edge_length_mm)
            throw std::invalid_argument(field + " fillet radius_mm must be positive");
        BRepFilletAPI_MakeFillet mk(base_shape);
        TopTools_IndexedMapOfShape edges;
        TopExp::MapShapes(base_shape, TopAbs_EDGE, edges);
        int selected = 0;
        for (int i = 1; i <= edges.Extent(); ++i) {
            const auto& e = TopoDS::Edge(edges(i));
            if (edge_matches_selector(e, feat.edges, zmin, zmax)) {
                mk.Add(feat.radius_mm, e);
                ++selected;
            }
        }
        if (selected == 0)
            throw std::invalid_argument(field + " fillet matched zero edges for selector " + feat.edges);
        mk.Build();
        if (!mk.IsDone() || mk.Shape().IsNull() || !BRepCheck_Analyzer(mk.Shape()).IsValid())
            throw std::runtime_error(field + " fillet failed (radius may exceed adjacent face limits)");
        result = mk.Shape();
    } else if (feat.type == "chamfer") {
        if (!std::isfinite(feat.distance_mm) || feat.distance_mm < min_edge_length_mm)
            throw std::invalid_argument(field + " chamfer distance_mm must be positive");
        BRepFilletAPI_MakeChamfer mk(base_shape);
        TopTools_IndexedMapOfShape edges;
        TopExp::MapShapes(base_shape, TopAbs_EDGE, edges);
        int selected = 0;
        for (int i = 1; i <= edges.Extent(); ++i) {
            const auto& e = TopoDS::Edge(edges(i));
            if (edge_matches_selector(e, feat.edges, zmin, zmax)) {
                mk.Add(feat.distance_mm, e);
                ++selected;
            }
        }
        if (selected == 0)
            throw std::invalid_argument(field + " chamfer matched zero edges for selector " + feat.edges);
        mk.Build();
        if (!mk.IsDone() || mk.Shape().IsNull() || !BRepCheck_Analyzer(mk.Shape()).IsValid())
            throw std::runtime_error(field + " chamfer failed (distance may exceed adjacent face limits)");
        result = mk.Shape();
    } else {
        throw std::invalid_argument(field + " unsupported feature type: " + feat.type);
    }

    props = measure(result, field);
    if (prev_vol - props.Mass() <= 64 * std::numeric_limits<double>::epsilon() * prev_vol)
        throw std::runtime_error(field + " removes no measurable volume");
    return result;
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
Mesh triangulate(const TopoDS_Shape& solid, double thickness_mm) {
    // OCCT can omit narrow side faces below the display deflection. Mesh
    // a uniformly scaled copy of that exact solid in those cases. Powers
    // of two preserve binary coordinates on the return to local mm. The
    // B-Rep used for integration, booleans and validity is never rescaled.
    constexpr double deflection_mm = 0.01;
    const double scale = thickness_mm < deflection_mm
        ? std::ldexp(1., std::ilogb(deflection_mm / thickness_mm) + 1) : 1.;
    TopoDS_Shape display = solid;
    if (scale > 1.) {
        gp_Trsf grow;
        grow.SetScale(gp_Pnt(), scale);
        display = BRepBuilderAPI_Transform(solid, grow, true).Shape();
    }
    BRepMesh_IncrementalMesh mesher(display, deflection_mm, false, 0.25, false);
    if (!mesher.IsDone()) throw std::runtime_error("OCCT display meshing failed");
    Mesh mesh;
    for (TopExp_Explorer faces(display, TopAbs_FACE); faces.More(); faces.Next()) {
        const auto& face = TopoDS::Face(faces.Current());
        TopLoc_Location location;
        const auto& poly = BRep_Tool::Triangulation(face, location);
        if (poly.IsNull() || !poly->NbTriangles()) throw std::runtime_error("missing OCCT face mesh");
        const auto base = mesh.vertices_mm.size();
        if (base + poly->NbNodes() > UINT32_MAX) throw std::runtime_error("mesh index overflow");
        const auto& transform = location.Transformation();
        for (int i = 1; i <= poly->NbNodes(); ++i) {
            const auto p = poly->Node(i).Transformed(transform);
            mesh.vertices_mm.push_back({p.X() / scale, p.Y() / scale, p.Z() / scale});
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
    result.volume_mm3 = props.Mass();
    result.solid_count = 1;
    result.brep_valid = true;
    result.mass_kg = props.Mass() * kg_per_mm3;
    if (!std::isfinite(result.volume_mm3) || result.volume_mm3 <= 0)
        throw std::runtime_error("invalid part volume");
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

std::string base64_encode(std::string_view raw) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((raw.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= raw.size()) {
        const std::uint32_t v =
            (static_cast<std::uint32_t>(static_cast<unsigned char>(raw[i])) << 16) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(raw[i + 1])) << 8) |
            static_cast<std::uint32_t>(static_cast<unsigned char>(raw[i + 2]));
        out.push_back(kAlphabet[(v >> 18) & 0x3F]);
        out.push_back(kAlphabet[(v >> 12) & 0x3F]);
        out.push_back(kAlphabet[(v >> 6) & 0x3F]);
        out.push_back(kAlphabet[v & 0x3F]);
        i += 3;
    }
    const std::size_t rem = raw.size() - i;
    if (rem == 1) {
        const std::uint32_t v = static_cast<std::uint32_t>(static_cast<unsigned char>(raw[i])) << 16;
        out.push_back(kAlphabet[(v >> 18) & 0x3F]);
        out.push_back(kAlphabet[(v >> 12) & 0x3F]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2) {
        const std::uint32_t v =
            (static_cast<std::uint32_t>(static_cast<unsigned char>(raw[i])) << 16) |
            (static_cast<std::uint32_t>(static_cast<unsigned char>(raw[i + 1])) << 8);
        out.push_back(kAlphabet[(v >> 18) & 0x3F]);
        out.push_back(kAlphabet[(v >> 12) & 0x3F]);
        out.push_back(kAlphabet[(v >> 6) & 0x3F]);
        out.push_back('=');
    }
    return out;
}

std::string base64_decode(std::string_view encoded) {
    if (encoded.empty() || (encoded.size() % 4) != 0)
        throw std::invalid_argument("invalid base64 length");
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    out.reserve((encoded.size() / 4) * 3);
    for (std::size_t i = 0; i < encoded.size(); i += 4) {
        const unsigned char c0 = static_cast<unsigned char>(encoded[i]);
        const unsigned char c1 = static_cast<unsigned char>(encoded[i + 1]);
        const unsigned char c2 = static_cast<unsigned char>(encoded[i + 2]);
        const unsigned char c3 = static_cast<unsigned char>(encoded[i + 3]);
        const int v0 = val(c0), v1 = val(c1);
        if (v0 < 0 || v1 < 0) throw std::invalid_argument("invalid base64 character");
        if (c2 == '=' && c3 == '=') {
            if (i + 4 != encoded.size()) throw std::invalid_argument("unexpected base64 padding");
            out.push_back(static_cast<char>((v0 << 2) | (v1 >> 4)));
        } else if (c3 == '=') {
            if (i + 4 != encoded.size()) throw std::invalid_argument("unexpected base64 padding");
            const int v2 = val(c2);
            if (v2 < 0) throw std::invalid_argument("invalid base64 character");
            out.push_back(static_cast<char>((v0 << 2) | (v1 >> 4)));
            out.push_back(static_cast<char>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        } else {
            const int v2 = val(c2), v3 = val(c3);
            if (v2 < 0 || v3 < 0) throw std::invalid_argument("invalid base64 character");
            out.push_back(static_cast<char>((v0 << 2) | (v1 >> 4)));
            out.push_back(static_cast<char>(((v1 & 0x0F) << 4) | (v2 >> 2)));
            out.push_back(static_cast<char>(((v2 & 0x03) << 6) | v3));
        }
    }
    return out;
}

gp_Trsf pose_rotation_trsf(const Pose& pose) {
    const auto xyz = pose_effective_xyz_deg(pose);
    const double rx = std::remainder(xyz[0], 360.0);
    const double ry = std::remainder(xyz[1], 360.0);
    const double rz = std::remainder(xyz[2], 360.0);
    gp_Trsf trsf;
    if (rx == 0.0 && ry == 0.0) {
        if (rz != 0.0) {
            trsf.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)),
                             rz * (std::numbers::pi / 180.0));
        }
        return trsf;
    }
    gp_Trsf tx, ty, tz;
    if (rx != 0.0)
        tx.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(1.0, 0.0, 0.0)), rx * (std::numbers::pi / 180.0));
    if (ry != 0.0)
        ty.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 1.0, 0.0)), ry * (std::numbers::pi / 180.0));
    if (rz != 0.0)
        tz.SetRotation(gp_Ax1(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0)), rz * (std::numbers::pi / 180.0));
    // Matches pose_rotate_vec: R = Rz * Ry * Rx
    trsf = tz;
    trsf.Multiply(ty);
    trsf.Multiply(tx);
    return trsf;
}

gp_Trsf pose_full_trsf_mm(const Pose& pose) {
    gp_Trsf trans;
    trans.SetTranslation(gp_Vec(pose.position_mm[0], pose.position_mm[1], pose.position_mm[2]));
    trans.Multiply(pose_rotation_trsf(pose));
    return trans;
}

std::string serialize_shape_brep_base64(const TopoDS_Shape& shape) {
    if (shape.IsNull()) throw std::invalid_argument("cannot serialize null OCCT shape");
    std::ostringstream oss(std::ios::binary);
    BRepTools::Write(shape, oss, /*withTriangles=*/false, /*withNormals=*/false,
                     TopTools_FormatVersion_VERSION_3);
    const std::string raw = oss.str();
    if (raw.empty()) throw std::runtime_error("OCCT BRepTools::Write produced empty output");
    return base64_encode(raw);
}

TopoDS_Shape deserialize_shape_brep_base64(std::string_view encoded, const std::string& field) {
    const std::string raw = base64_decode(encoded);
    std::istringstream iss(raw, std::ios::binary);
    TopoDS_Shape shape;
    BRep_Builder builder;
    BRepTools::Read(shape, iss, builder);
    if (shape.IsNull() || !BRepCheck_Analyzer(shape).IsValid())
        throw std::invalid_argument(field + " contains invalid or corrupt OCCT B-Rep data");
    return shape;
}

void validate_simple_polygon(const Outline& points, const Vec3& origin_mm, const std::string& field) {
    const auto count = open_vertex_count(points);
    if (count < 3)
        throw std::invalid_argument(field + " requires at least three distinct vertices");
    if (count > max_outline_vertices)
        throw std::invalid_argument(field + " exceeds maximum vertex limit (" +
                                    std::to_string(max_outline_vertices) + ")");

    std::vector<std::array<double, 2>> local(count);
    double max_err = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        const double x = points[i][0], y = points[i][1];
        if (!std::isfinite(x) || !std::isfinite(y))
            throw std::invalid_argument(field + " vertex " + std::to_string(i + 1) + " is non-finite");
        const double lx = x - origin_mm[0];
        const double ly = y - origin_mm[1];
        if (!std::isfinite(lx) || !std::isfinite(ly))
            throw std::invalid_argument(field + " vertex " + std::to_string(i + 1) + " overflows local coordinates");
        local[i] = {lx, ly};
        max_err = std::max(max_err, std::max(localization_error_mm(x, lx), localization_error_mm(y, ly)));
    }
    const double tol = std::max(min_edge_length_mm, 16.0 * max_err);

    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        if (std::hypot(b[0] - a[0], b[1] - a[1]) <= tol) {
            const std::string tag = (i + 1 == count) ? "closing edge" : ("edge " + std::to_string(i + 1));
            throw std::invalid_argument(field + " " + tag + " has zero or unresolvable length");
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t j = i + 1; j < count; ++j) {
            if (std::hypot(local[j][0] - local[i][0], local[j][1] - local[i][1]) <= tol) {
                throw std::invalid_argument(field + " has duplicate vertex " + std::to_string(i + 1) +
                                            " and " + std::to_string(j + 1));
            }
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& prev = local[(i + count - 1) % count];
        const auto& curr = local[i];
        const auto& next = local[(i + 1) % count];
        const double ux = curr[0] - prev[0], uy = curr[1] - prev[1];
        const double wx = next[0] - curr[0], wy = next[1] - curr[1];
        const double lu = std::hypot(ux, uy), lw = std::hypot(wx, wy);
        const double cross = ux * wy - uy * wx;
        const double dot = ux * wx + uy * wy;
        // Same-direction collinear intermediate vertices (dot > 0) are valid and preserved.
        // Reverse/180-degree foldbacks (dot <= 0) create overlapping edges and must be rejected.
        if (std::abs(cross) <= 1e-11 * lu * lw && dot <= 0.0) {
            const std::size_t e1 = (i == 0) ? count : i;
            const std::size_t e2 = i + 1;
            throw std::invalid_argument(field + " edges " + std::to_string(e1) + " and " +
                                        std::to_string(e2) + " fold back or overlap");
        }
    }
    struct EdgeBox {
        double min_x, max_x, min_y, max_y;
    };
    std::vector<EdgeBox> edge_boxes(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        edge_boxes[i] = {
            std::min(a[0], b[0]) - tol,
            std::max(a[0], b[0]) + tol,
            std::min(a[1], b[1]) - tol,
            std::max(a[1], b[1]) + tol,
        };
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        const auto& bi = edge_boxes[i];
        for (std::size_t j = i + 2; j < count; ++j) {
            if (i == 0 && j == count - 1) continue;
            const auto& bj = edge_boxes[j];
            if (bi.max_x < bj.min_x || bj.max_x < bi.min_x ||
                bi.max_y < bj.min_y || bj.max_y < bi.min_y) {
                continue;
            }
            const auto& c = local[j];
            const auto& d = local[(j + 1) % count];
            if (segments_intersect_or_touch(a[0], a[1], b[0], b[1], c[0], c[1], d[0], d[1], tol)) {
                const std::string second = (j + 1 == count)
                    ? ("closing edge (" + std::to_string(j + 1) + ")")
                    : ("edge " + std::to_string(j + 1));
                throw std::invalid_argument(field + " edge " + std::to_string(i + 1) +
                                            " intersects or touches " + second);
            }
        }
    }
    double twice_area = 0.0;
    double perimeter = 0.0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& a = local[i];
        const auto& b = local[(i + 1) % count];
        twice_area += a[0] * b[1] - b[0] * a[1];
        perimeter += std::hypot(b[0] - a[0], b[1] - a[1]);
    }
    const double area = 0.5 * std::abs(twice_area);
    const double area_tol = std::max(min_edge_length_mm * min_edge_length_mm, tol * perimeter * 0.5);
    if (!std::isfinite(area) || area <= area_tol)
        throw std::invalid_argument(field + " has zero or unresolvable area (all collinear)");
}

bool point_in_polygon_strict(const Outline& poly, double x_mm, double y_mm, double margin_mm) {
    if (!std::isfinite(x_mm) || !std::isfinite(y_mm)) return false;
    const auto count = open_vertex_count(poly);
    if (count < 3) return false;
    bool inside = false;
    for (std::size_t i = 0, j = count - 1; i < count; j = i++) {
        const double xi = poly[i][0], yi = poly[i][1];
        const double xj = poly[j][0], yj = poly[j][1];
        if (point_to_segment_distance(x_mm, y_mm, xj, yj, xi, yi) <= margin_mm)
            return false;
        const bool intersects = ((yi > y_mm) != (yj > y_mm)) &&
            (x_mm < (xj - xi) * (y_mm - yi) / (yj - yi) + xi);
        if (intersects) inside = !inside;
    }
    return inside;
}

bool point_in_part_strict(const Part& part, double x_mm, double y_mm, double margin_mm) {
    if (part.brep_data.has_value() || !part.profile.type.empty() || !part.features.empty() || part.workplane.active) {
        try {
            Vec3 origin_mm{};
            TopoDS_Shape shape = build_part_shape_occt(part, origin_mm, /*world_placed=*/true);
            const Vec3 w = pose_local_to_world_mm(part.pose, {x_mm, y_mm, 0.0});
            BRepClass3d_SolidClassifier clf(shape, gp_Pnt(w[0], w[1], w[2]), std::max(1e-7, margin_mm));
            return clf.State() == TopAbs_IN;
        } catch (...) {
            return false;
        }
    }
    if (!point_in_polygon_strict(part.outline_mm, x_mm, y_mm, margin_mm)) return false;
    for (const auto& cut : part.cuts_mm) {
        const auto count = open_vertex_count(cut);
        if (count < 3) continue;
        // Must be strictly outside each through-cut (including boundary margin).
        bool in_cut = false;
        for (std::size_t i = 0, j = count - 1; i < count; j = i++) {
            const double xi = cut[i][0], yi = cut[i][1];
            const double xj = cut[j][0], yj = cut[j][1];
            if (point_to_segment_distance(x_mm, y_mm, xj, yj, xi, yi) <= margin_mm)
                return false;
            const bool intersects = ((yi > y_mm) != (yj > y_mm)) &&
                (x_mm < (xj - xi) * (y_mm - yi) / (yj - yi) + xi);
            if (intersects) in_cut = !in_cut;
        }
        if (in_cut) return false;
    }
    return true;
}

TopoDS_Shape build_part_shape_occt(const Part& part, Vec3& origin_mm_out, bool world_placed) {
    std::string field = part.brep_data.has_value() ? "brep_data" : "outline_mm";
    const auto local_origin_mm = profile_origin_mm(part);
    TopoDS_Shape shape;
    if (part.brep_data.has_value()) {
        shape = deserialize_shape_brep_base64(*part.brep_data, field);
    } else if (part.profile.type.empty() || part.profile.type == "polygon") {
        const auto& pts = part.profile.type == "polygon" ? part.profile.points_mm : part.outline_mm;
        shape = extrude(pts, local_origin_mm, part.thickness_mm, field);
    } else if (part.profile.type == "circle") {
        field = "profile";
        shape = extrude_circle(part.profile.center_mm, part.profile.radius_mm, local_origin_mm,
                               -part.thickness_mm / 2.0, part.thickness_mm, field);
    } else if (part.profile.type == "slot") {
        field = "profile";
        shape = extrude_slot(part.profile.start_mm, part.profile.end_mm, part.profile.width_mm,
                             local_origin_mm, -part.thickness_mm / 2.0, part.thickness_mm, field);
    } else if (part.profile.type == "sketch") {
        field = "profile";
        shape = extrude_sketch(part.profile.segments, local_origin_mm,
                               -part.thickness_mm / 2.0, part.thickness_mm, field);
    } else {
        throw std::invalid_argument("unsupported profile.type: " + part.profile.type);
    }

    auto props = measure(shape, field);
    for (std::size_t i = 0; i < part.cuts_mm.size(); ++i) {
        field = "cuts_mm[" + std::to_string(i) + "]";
        auto tool = extrude(part.cuts_mm[i], local_origin_mm, part.thickness_mm, field);
        BRepAlgoAPI_Cut cut(shape, tool);
        if (!cut.IsDone() || cut.Shape().IsNull() || !BRepCheck_Analyzer(cut.Shape()).IsValid())
            throw std::runtime_error(field + " boolean subtraction failed");
        shape = cut.Shape();
        const double previous = props.Mass();
        props = measure(shape, field);
        if (previous - props.Mass() <= 64 * std::numeric_limits<double>::epsilon() * previous)
            throw std::runtime_error(field + " removes no measurable volume");
    }
    for (std::size_t i = 0; i < part.features.size(); ++i) {
        field = "features[" + std::to_string(i) + "]";
        shape = apply_feature(shape, props, part.features[i], local_origin_mm, field);
    }

    Vec3 effective_local_origin_mm = local_origin_mm;
    if (part.workplane.active) {
        field = "workplane";
        const double pre_wp_vol = props.Mass();
        const gp_Ax3 standard_ax;
        const gp_Ax3 target_ax(
            gp_Pnt(part.workplane.origin_mm[0], part.workplane.origin_mm[1], part.workplane.origin_mm[2]),
            gp_Dir(part.workplane.normal[0], part.workplane.normal[1], part.workplane.normal[2]),
            gp_Dir(part.workplane.x_axis[0], part.workplane.x_axis[1], part.workplane.x_axis[2]));
        gp_Trsf wp_trsf;
        wp_trsf.SetDisplacement(standard_ax, target_ax);
        // Move sketch local origin along the workplane so origin tracks the plane placement.
        gp_Pnt mapped_origin(local_origin_mm[0], local_origin_mm[1], local_origin_mm[2]);
        mapped_origin.Transform(wp_trsf);
        effective_local_origin_mm = {mapped_origin.X(), mapped_origin.Y(), mapped_origin.Z()};
        // Keep shape centered at effective_local_origin_mm before world pose transform.
        gp_Trsf wp_rot;
        wp_rot.SetDisplacement(
            gp_Ax3(gp_Pnt(0.0, 0.0, 0.0), gp_Dir(0.0, 0.0, 1.0), gp_Dir(1.0, 0.0, 0.0)),
            gp_Ax3(gp_Pnt(0.0, 0.0, 0.0),
                   gp_Dir(part.workplane.normal[0], part.workplane.normal[1], part.workplane.normal[2]),
                   gp_Dir(part.workplane.x_axis[0], part.workplane.x_axis[1], part.workplane.x_axis[2])));
        BRepBuilderAPI_Transform wp_xform(shape, wp_rot, true);
        if (!wp_xform.IsDone() || wp_xform.Shape().IsNull() || !BRepCheck_Analyzer(wp_xform.Shape()).IsValid())
            throw std::runtime_error("workplane transform produced invalid B-Rep");
        shape = wp_xform.Shape();
        props = measure(shape, field);
        if (std::abs(props.Mass() - pre_wp_vol) > 1e-7 * std::max(1.0, pre_wp_vol))
            throw std::runtime_error("workplane transform altered solid volume beyond tolerance");
    }

    const double local_vol_mm3 = props.Mass();
    const auto world_origin_mm = pose_local_to_world_mm(part.pose, effective_local_origin_mm);
    for (double c : world_origin_mm) {
        if (!std::isfinite(c)) throw std::invalid_argument("pose overflows world coordinates");
    }
    const auto xyz = pose_effective_xyz_deg(part.pose);
    const bool has_rot = std::remainder(xyz[0], 360.0) != 0.0 ||
                         std::remainder(xyz[1], 360.0) != 0.0 ||
                         std::remainder(xyz[2], 360.0) != 0.0;
    if (has_rot) {
        field = "pose";
        const gp_Trsf rot = pose_rotation_trsf(part.pose);
        BRepBuilderAPI_Transform xform(shape, rot, true);
        if (!xform.IsDone() || xform.Shape().IsNull() || !BRepCheck_Analyzer(xform.Shape()).IsValid())
            throw std::runtime_error("pose rotation produced invalid B-Rep");
        shape = xform.Shape();
        props = measure(shape, field);
        if (std::abs(props.Mass() - local_vol_mm3) > 1e-7 * std::max(1.0, local_vol_mm3))
            throw std::runtime_error("pose rotation altered solid volume beyond tolerance");
    }

    origin_mm_out = world_origin_mm;
    if (world_placed && (world_origin_mm[0] != 0.0 || world_origin_mm[1] != 0.0 || world_origin_mm[2] != 0.0)) {
        gp_Trsf trans;
        trans.SetTranslation(gp_Vec(world_origin_mm[0], world_origin_mm[1], world_origin_mm[2]));
        BRepBuilderAPI_Transform placed(shape, trans, true);
        if (!placed.IsDone() || placed.Shape().IsNull())
            throw std::runtime_error("world placement transform failed");
        shape = placed.Shape();
    }
    return shape;
}

MassProperties compile_geometry(const Part& part, Mesh* mesh, GeometryTimings* timings) {
    std::string field = part.brep_data.has_value() ? "brep_data" : "outline_mm";
    try {
        const auto t0 = Clock::now();
        Vec3 world_origin_mm{};
        TopoDS_Shape shape = build_part_shape_occt(part, world_origin_mm, /*world_placed=*/false);
        auto props = measure(shape, field);

        double com_err_m = 0.0;
        const auto local_origin_mm = profile_origin_mm(part);
        if (!part.brep_data.has_value() && part.profile.type.empty() && !part.workplane.active && !pose_is_3d_tilted(part.pose)) {
            com_err_m = com_input_error_m(part, local_origin_mm, props);
        }
        if (part.pose.explicit_in_json) {
            double pose_err_mm = 0.0;
            for (int i = 0; i < 3; ++i)
                pose_err_mm = std::max(pose_err_mm, localization_error_mm(world_origin_mm[i], local_origin_mm[i]));
            com_err_m += pose_err_mm * 1e-3;
        }
        auto result = to_si(props, part.density_kg_m3);
        result.origin_mm = world_origin_mm;
        result.com_input_error_m = com_err_m;
        const auto t1 = Clock::now();
        if (timings) timings->occt_build_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        if (mesh) {
            double mesh_scale_ref = part.thickness_mm;
            if (mesh_scale_ref < min_thickness_mm) {
                double z0 = 0.0, z1 = 0.0;
                compute_shape_z_bounds(shape, z0, z1);
                mesh_scale_ref = std::max(min_thickness_mm, z1 - z0);
            }
            *mesh = triangulate(shape, mesh_scale_ref);
            const auto t2 = Clock::now();
            if (timings) timings->occt_mesh_ms = std::chrono::duration<double, std::milli>(t2 - t1).count();
        }
        return result;
    } catch (const Standard_Failure& error) {
        std::ostringstream message;
        message << field << " OCCT failure: ";
        error.Print(message);
        throw std::runtime_error(message.str());
    }
}

}  // namespace world
