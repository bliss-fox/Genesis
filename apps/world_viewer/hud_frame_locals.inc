// hud_frame_locals.inc - included at the top of Client::Compose and every Compose stage
// (ADR-022). Requires `HudFrame& f`. Re-binds the former Compose() locals by reference
// and re-declares its drawing lambdas verbatim.
    [[maybe_unused]] auto& cmd = f.cmd;
    [[maybe_unused]] const float& scale = f.scale;
    [[maybe_unused]] const float& W = f.W;
    [[maybe_unused]] const float& H = f.H;
    [[maybe_unused]] const float& px = f.px;
    [[maybe_unused]] auto box = [&](float x, float y, float w, float h, Color color, float radius = 0.f, float rotation = 0.f) {
        wi::image::Params fx;
        fx.pos = {x * scale, y * scale, 0};
        fx.siz = {w * scale, h * scale};
        fx.rotation = rotation;
        fx.color = color.toFloat4();
        if (radius > 0) {
            fx.enableCornerRounding();
            for (auto& c : fx.corners_rounding) c.radius = radius * scale;
        }
        wi::image::Draw(nullptr, fx, cmd);
    };
    [[maybe_unused]] auto text = [&](float x, float y, const std::wstring& str, int size, Color color, int style = -1,
                    wi::font::Alignment align = wi::font::WIFALIGN_LEFT, float wrap = -1.f) {
        wi::font::Params p;
        p.position = {x * scale, y * scale, 0};
        p.size = size;
        p.scaling = scale;
        p.style = style < 0 ? chinese : style;
        p.color = color;
        p.h_align = align;
        p.v_align = wi::font::WIFALIGN_CENTER;
        p.h_wrap = wrap;
        wi::font::Draw(str, p, cmd);
    };
    [[maybe_unused]] auto circle = [&](float x, float y, float r, Color color) {
        box(x - r, y - r, 2 * r, 2 * r, color, r);
    };
    [[maybe_unused]] auto line = [&](XMFLOAT2 from, XMFLOAT2 to, Color color, float thickness) {
        float angle = atan2f(to.y - from.y, to.x - from.x);
        float len = hypotf(to.x - from.x, to.y - from.y);
        if (len > .1f) box(from.x + sinf(angle) * thickness * .5f, from.y - cosf(angle) * thickness * .5f,
                           len, thickness, color, 0, angle);
    };
    [[maybe_unused]] auto ui = [&](XMFLOAT2 p) { return XMFLOAT2{p.x / px, p.y / px}; };
    [[maybe_unused]] auto proj_ui = [&](XYZ mm) { return ui(viewport.project_mm(mm)); };
    [[maybe_unused]] auto visible = [&](XMFLOAT2 q) {
        return q.x >= 0 && q.y >= 60 && q.x < W && q.y < H - 50;
    };
    // The box and the input region share a single layout in canvas units.
    [[maybe_unused]] auto panel = [&](Overlay area, float x, float y, float w, float h, Color color = ink, float r = 6,
                     std::string tag = {}) {
        box(x, y, w, h, color, r);
        viewport.overlay(area, x * px, y * px, w * px, h * px, std::move(tag));
    };
    [[maybe_unused]] const auto& fixed = f.fixed;
    [[maybe_unused]] auto fixed_panel = [&](int index, Overlay area = Overlay::block, Color color = ink, float radius = 6) {
        auto r = fixed[index];
        panel(area, r.x, r.y, r.w, r.h, color, radius);
    };
    [[maybe_unused]] auto grip = [&](XMFLOAT2 q, Color axis_c, bool halo) {
        if (halo) circle(q.x, q.y, 17, {255, 235, 175, 70});
        circle(q.x, q.y, 13, ink);
        circle(q.x, q.y, 11, axis_c);
        circle(q.x, q.y, 8, ink);
        circle(q.x, q.y, 3.5f, axis_c);
    };
    [[maybe_unused]] auto& live_grip = f.live_grip;
    [[maybe_unused]] auto hot = [&](float x, float y, float w, float h) {
        return mouse.x / px >= x && mouse.x / px < x + w && mouse.y / px >= y && mouse.y / px < y + h;
    };
    [[maybe_unused]] auto& has_part = f.has_part;
    [[maybe_unused]] auto& pe_invalid = f.pe_invalid;
    [[maybe_unused]] auto& show_edit_error = f.show_edit_error;
    [[maybe_unused]] auto& active_error_text = f.active_error_text;
    [[maybe_unused]] auto& show_notice = f.show_notice;
    [[maybe_unused]] auto& extra_fixed_rects = f.extra_fixed_rects;
    [[maybe_unused]] auto& transient_rects = f.transient_rects;
    [[maybe_unused]] auto& has_hinge = f.has_hinge;
    [[maybe_unused]] auto& is_empty = f.is_empty;
    [[maybe_unused]] auto& numeric = f.numeric;
    [[maybe_unused]] auto& selected = f.selected;
    [[maybe_unused]] auto& hover = f.hover;
    [[maybe_unused]] auto& gravity = f.gravity;
