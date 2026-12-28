#include "ui_labels.hpp"
#include "ui_input.hpp"

#include <cstdio>
#include <stdexcept>

namespace {
using namespace genesis::ui;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void check_viewport() {
    const ImRect area(343, 86, 572, 709);
    const ImRect handles(400, 387, 580, 590);
    const ImVec2 padding(10, 6);
    std::vector<Label> labels{
        {"conn-gantry", {354, 408}},
        {"conn-jaw-l-左夹爪长标签连续编号DX12JAWLEND", {379, 468}},
        {"conn-jaw-r", {330, 500}},
        {"工位一搬运滑台长零件名称##TRANSFERBASEEND", area.Min, true, false, true},
    };
    place_labels(labels, area, handles, padding, 6);
    for (const auto& l : labels) {
        require(l.box && area.Contains(*l.box) && !l.box->Overlaps(handles), "clipped label or gizmo overlap");
        const auto text = ImGui::CalcTextSize(l.text.c_str(), nullptr, false, l.wrap_width);
        require(l.box->GetWidth() >= text.x && l.box->GetHeight() >= text.y, "incomplete text box");
        for (const auto& other : labels) {
            if (!other.part_caption) require(!l.box->Contains(other.anchor), "label covered pin");
            if (&l != &other) require(other.box && !l.box->Overlaps(*other.box), "overlapping labels");
        }
    }
    require(labels.front().box->GetHeight() >= 2 * ImGui::GetFontSize(), "part caption did not wrap");

    // With space for one label, selecting another pin must expose its complete ID.
    std::vector<Label> crowded{{"longer", {90, 96}}, {"short", {90, 96}, true}};
    place_labels(crowded, ImRect(0, 0, 180, 100), {}, padding, 6);
    for (const auto& l : crowded) require(l.box.has_value() == l.selected, "wrong overflow priority");
    place_labels(crowded, ImRect(0, 0, 18, 50), {}, padding, 6);
    for (const auto& l : crowded) require(!l.box, "stale box in collapsed viewport");
}

void check_rows() {
    auto& io = ImGui::GetIO();
    const std::string name = "零件##搬运滑台连续编号TRANSFERBASEEND";
    // Let ImGui establish the window and hover target before the press/release.
    for (int frame = 0; frame < 4; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({210, 540});
        ImGui::Begin("parts", nullptr, ImGuiWindowFlags_NoDecoration);
        const float width = ImGui::GetContentRegionAvail().x;
        const float height = ImGui::CalcTextSize(name.c_str(), nullptr, false, width).y;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const bool pressed = wrapped_row("##part", "a###suffix", name, false);
        const auto id = ImGui::GetItemID();
        require(height >= 2 * ImGui::GetFontSize() && ImGui::GetItemRectSize().y >= height, "short hit box");
        require(pressed == (frame == 3), "last line click missed");
        require(!wrapped_row("##part", "b###suffix", name, false) && id != ImGui::GetItemID(), "aliased rows");
        if (frame == 0) check_viewport();
        ImGui::End();
        ImGui::Render();
        io.AddMousePosEvent(pos.x + 5, pos.y + height - 4);
        if (frame == 1 || frame == 2) io.AddMouseButtonEvent(0, frame == 1);
    }
}

void check_pointer_routing() {
    auto& io = ImGui::GetIO();
    for (int frame = 0; frame < 5; ++frame) {
        io.AddMousePosEvent(frame < 3 ? 700.0f : 144.0f, 444);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({210, 540});
        ImGui::Begin("sidebar", nullptr, ImGuiWindowFlags_NoDecoration);
        ImGui::End();
        ImGui::Render();
        if (frame == 2 || frame == 4) {
            require(io.WantCaptureMouse == (frame == 4), "stale position fixture invalid");
            require(captures_pointer_at({144, 444}), "fast click leaked through the sidebar");
            require(!captures_pointer_at({700, 444}), "fast click did not reach the viewport");
        }
    }
}

void check_wide_bom() {
    auto& io = ImGui::GetIO();
    const std::string number = "零件编号12345678901234567890TRANSFERBASEEND";
    for (int frame = 0; frame < 4; ++frame) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize({560, 540});
        ImGui::Begin("bom", nullptr, ImGuiWindowFlags_NoDecoration);
        require(ImGui::BeginTable("items", 4, ImGuiTableFlags_SizingStretchSame), "missing BOM table");
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        const float height = column_height(1, number);
        const bool pressed = wrapped_row("##bom", "row", "夹爪", false, ImGuiSelectableFlags_SpanAllColumns, height);
        require(pressed == (frame == 3), "part number continuation did not select the row");
        ImGui::TableSetColumnIndex(1);
        const auto pos = ImGui::GetCursorScreenPos();
        ImGui::TextWrapped("%s", number.c_str());
        require(height == ImGui::GetItemRectSize().y && height > ImGui::GetFontSize(), "wrong BOM row height");
        ImGui::EndTable();
        ImGui::End();
        ImGui::Render();
        io.AddMousePosEvent(pos.x + 5, pos.y + height - 4);
        if (frame == 1 || frame == 2) io.AddMouseButtonEvent(0, frame == 1);
    }
}
} // namespace

int main() {
    ImGui::CreateContext();
    try {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {938, 975};
        ImFontConfig config{};
        config.OversampleH = config.OversampleV = 1;
        config.PixelSnapH = true;
        require(io.Fonts->AddFontFromFileTTF("fonts/NotoSansCJKsc-Regular.otf", 24.0f, &config,
                                             io.Fonts->GetGlyphRangesChineseFull()) && io.Fonts->Build(),
                "failed to load bundled CJK font");
        check_rows();
        check_wide_bom();
        check_pointer_routing();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        ImGui::DestroyContext();
        return 1;
    }
    ImGui::DestroyContext();
    return 0;
}
