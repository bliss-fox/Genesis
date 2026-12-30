#include "imgui_backend.hpp"
#include "ui_input.hpp"
#include "studio.hpp"

#include <backends/imgui_impl_win32.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace genesis::ui {
namespace {

std::vector<uint8_t> read_binary_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) {
        throw std::runtime_error("Missing ImGui compiled shader: " + p.string());
    }
    const auto sz = ifs.tellg();
    if (sz <= 0) {
        throw std::runtime_error("Empty ImGui compiled shader: " + p.string());
    }
    std::vector<uint8_t> buf(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    ifs.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

std::filesystem::path find_cjk_font_path() {
    wchar_t win_dir[MAX_PATH]{};
    GetWindowsDirectoryW(win_dir, MAX_PATH);
    const std::filesystem::path fonts_dir = std::filesystem::path(win_dir) / L"Fonts";
    for (const wchar_t* candidate : {L"msyh.ttc", L"Deng.ttf", L"simhei.ttf", L"simsun.ttc"}) {
        const auto p = fonts_dir / candidate;
        if (std::filesystem::is_regular_file(p)) return p;
    }
    return {};
}

} // namespace

ImGuiWickedBackend::~ImGuiWickedBackend() {
    shutdown();
}

bool ImGuiWickedBackend::init(HWND hwnd, wi::graphics::GraphicsDevice* device,
                              const std::filesystem::path& runtime_dir, float dpi_scale, bool skip_system_cjk_font) {
    if (initialized_) return true;
    if (!hwnd || !device) return false;
    hwnd_ = hwnd;
    device_ = device;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset; // DrawIndexed uses each command's VtxOffset
    io.IniFilename = nullptr; // deterministic clean dock layout per session

    // Rasterize the Chinese UI font at native DPI in Win32 physical client pixels.
    const float clamped_dpi = std::clamp(dpi_scale, 1.0f, 3.0f);
    const float font_px = std::clamp(std::round(16.0f * clamped_dpi), 15.0f, 36.0f);
    ImFontGlyphRangesBuilder ranges;
    ranges.AddRanges(io.Fonts->GetGlyphRangesChineseFull());
    ranges.AddChar(0x2192); // Right arrow used in PLC transition diagnostics.
    ranges.AddChar(0x03BC); // μs in sample clocks
    ranges.AddChar(0x2212); // minus on the canvas controls
    glyph_ranges_.clear();
    ranges.BuildRanges(&glyph_ranges_);
    ImFontGlyphRangesBuilder headings;
    headings.AddRanges(io.Fonts->GetGlyphRangesDefault());
    for (const auto scene:studio_scenes) headings.AddText(scene_name(scene));
    headings.AddText("选择场景我的作品留影工作台本机草稿直列六联机对置星形路动小齿");
    heading_ranges_.clear();
    headings.BuildRanges(&heading_ranges_);

    const auto load_font = [&](const std::filesystem::path& path, int oversample) {
        if (path.empty()) return false;
        const auto u8 = path.u8string();
        const std::string utf8_path(reinterpret_cast<const char*>(u8.data()), u8.size());
        ImFontConfig config{};
        config.OversampleH = oversample;
        config.OversampleV = oversample;
        config.PixelSnapH = true;
        ImFont* font = io.Fonts->AddFontFromFileTTF(utf8_path.c_str(), font_px, &config, glyph_ranges_.Data);
        // A small, separately rasterized display face keeps enlarged titles
        // crisp without allocating a second complete CJK atlas.
        auto face=path.parent_path()/L"msyhbd.ttc";
        if (!std::filesystem::is_regular_file(face)) face=path;
        const auto title_path=face.u8string();
        ImFontConfig display{};
        display.OversampleH=3;
        display.OversampleV=2;
        io.Fonts->AddFontFromFileTTF(reinterpret_cast<const char*>(title_path.c_str()),
            std::round(font_px*1.46f),&display,heading_ranges_.Data);
        if (font && io.Fonts->Build() && font->FindGlyphNoFallback(u'删') && font->FindGlyphNoFallback(0x2192))
            return true;
        io.Fonts->Clear();
        return false;
    };
    const auto system_font = skip_system_cjk_font ? std::filesystem::path{} : find_cjk_font_path();
    // The bundled font uses native-size sampling to keep the full CJK atlas compact.
    if (load_font(system_font, 2)) {
        font_source_ = "system_cjk";
    } else if (load_font(runtime_dir / "fonts" / "NotoSansCJKsc-Regular.otf", 1)) {
        font_source_ = "bundled_cjk";
    } else {
        shutdown();
        throw std::runtime_error("Cannot load Chinese UI font (fonts/NotoSansCJKsc-Regular.otf)");
    }

    apply_cad_theme(clamped_dpi);

    if (!load_shaders_and_pso(runtime_dir / "shaders" / "hlsl6") || !upload_font_atlas() ||
        !ImGui_ImplWin32_Init(hwnd_)) {
        shutdown();
        return false;
    }

    initialized_ = true;
    return true;
}

void ImGuiWickedBackend::shutdown() {
    if (!initialized_ && !ImGui::GetCurrentContext()) return;
    if (device_) {
        device_->WaitForGPU();
    }
    font_texture_ = {};
    sampler_ = {};
    pso_ = {};
    vs_ = {};
    ps_ = {};
    if (initialized_) {
        ImGui_ImplWin32_Shutdown();
    }
    if (ImPlot::GetCurrentContext()) {
        ImPlot::DestroyContext();
    }
    if (ImGui::GetCurrentContext()) {
        ImGui::DestroyContext();
    }
    initialized_ = false;
    hwnd_ = nullptr;
    device_ = nullptr;
    font_source_ = "";
}

LRESULT ImGuiWickedBackend::wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (!initialized_) return 0;
    // A modal dialog can swallow the key-up and return focus before the
    // next NewFrame. In that case ImGui only sees the final focus state.
    if (msg==WM_KILLFOCUS) clear_keys_before_frame_=true;
    return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam);
}

void ImGuiWickedBackend::new_frame(float physical_w, float physical_h) {
    if (!initialized_) return;
    if (clear_keys_before_frame_) {
        ImGui::GetIO().ClearInputKeys();
        clear_keys_before_frame_=false;
    }
    ImGui_ImplWin32_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(std::max(1.0f, physical_w), std::max(1.0f, physical_h));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    ImGui::NewFrame();
}

void ImGuiWickedBackend::render(wi::graphics::CommandList cmd) {
    if (!initialized_ || !device_) return;
    ImGui::Render();
    ImDrawData* draw_data = ImGui::GetDrawData();
    if (!draw_data || draw_data->TotalVtxCount <= 0 || draw_data->TotalIdxCount <= 0) return;

    const float fb_w = draw_data->DisplaySize.x * draw_data->FramebufferScale.x;
    const float fb_h = draw_data->DisplaySize.y * draw_data->FramebufferScale.y;
    if (fb_w <= 0.0f || fb_h <= 0.0f) return;

    const size_t vtx_bytes = static_cast<size_t>(draw_data->TotalVtxCount) * sizeof(ImDrawVert);
    const size_t idx_bytes = static_cast<size_t>(draw_data->TotalIdxCount) * sizeof(ImDrawIdx);
    auto vb_alloc = device_->AllocateGPU(vtx_bytes, cmd);
    auto ib_alloc = device_->AllocateGPU(idx_bytes, cmd);
    if (!vb_alloc.IsValid() || !ib_alloc.IsValid()) return;

    auto* vtx_dst = reinterpret_cast<ImDrawVert*>(vb_alloc.data);
    auto* idx_dst = reinterpret_cast<ImDrawIdx*>(ib_alloc.data);
    for (int n = 0; n < draw_data->CmdListsCount; ++n) {
        const ImDrawList* cl = draw_data->CmdLists[n];
        std::memcpy(vtx_dst, cl->VtxBuffer.Data, static_cast<size_t>(cl->VtxBuffer.Size) * sizeof(ImDrawVert));
        std::memcpy(idx_dst, cl->IdxBuffer.Data, static_cast<size_t>(cl->IdxBuffer.Size) * sizeof(ImDrawIdx));
        vtx_dst += cl->VtxBuffer.Size;
        idx_dst += cl->IdxBuffer.Size;
    }

    const float L = draw_data->DisplayPos.x;
    const float R = draw_data->DisplayPos.x + draw_data->DisplaySize.x;
    const float T = draw_data->DisplayPos.y;
    const float B = draw_data->DisplayPos.y + draw_data->DisplaySize.y;
    struct alignas(16) OrthoCB {
        float scale_x;
        float scale_y;
        float trans_x;
        float trans_y;
    };
    OrthoCB cb{
        2.0f / (R - L),
        2.0f / (T - B),
        (R + L) / (L - R),
        (T + B) / (B - T),
    };

    wi::graphics::Viewport vp{};
    vp.width = fb_w;
    vp.height = fb_h;
    device_->BindViewports(1, &vp, cmd);
    device_->BindPipelineState(&pso_, cmd);
    device_->BindDynamicConstantBuffer(cb, 0, cmd);
    device_->BindSampler(&sampler_, 0, cmd);
    const auto* bound_texture=&font_texture_;
    device_->BindResource(bound_texture, 0, cmd);

    const wi::graphics::GPUBuffer* vbs[] = {&vb_alloc.buffer};
    const uint32_t strides[] = {sizeof(ImDrawVert)};
    const uint64_t offsets[] = {vb_alloc.offset};
    device_->BindVertexBuffers(vbs, 0, 1, strides, offsets, cmd);
    device_->BindIndexBuffer(
        &ib_alloc.buffer,
        sizeof(ImDrawIdx) == 2 ? wi::graphics::IndexBufferFormat::UINT16 : wi::graphics::IndexBufferFormat::UINT32,
        ib_alloc.offset,
        cmd);

    const ImVec2 clip_off = draw_data->DisplayPos;
    const ImVec2 clip_scale = draw_data->FramebufferScale;
    int32_t global_vtx_offset = 0;
    uint32_t global_idx_offset = 0;

    for (int n = 0; n < draw_data->CmdListsCount; ++n) {
        const ImDrawList* cl = draw_data->CmdLists[n];
        for (int i = 0; i < cl->CmdBuffer.Size; ++i) {
            const ImDrawCmd* pcmd = &cl->CmdBuffer[i];
            if (pcmd->UserCallback != nullptr) {
                if (pcmd->UserCallback != ImDrawCallback_ResetRenderState) {
                    pcmd->UserCallback(cl, pcmd);
                }
            } else {
                const float x1 = std::max(0.0f, (pcmd->ClipRect.x - clip_off.x) * clip_scale.x);
                const float y1 = std::max(0.0f, (pcmd->ClipRect.y - clip_off.y) * clip_scale.y);
                const float x2 = std::min(fb_w, (pcmd->ClipRect.z - clip_off.x) * clip_scale.x);
                const float y2 = std::min(fb_h, (pcmd->ClipRect.w - clip_off.y) * clip_scale.y);
                if (x2 <= x1 || y2 <= y1) continue;
                const auto* texture=reinterpret_cast<const wi::graphics::Texture*>(pcmd->GetTexID());
                if (!texture) texture=&font_texture_;
                if (texture!=bound_texture) {
                    device_->BindResource(texture,0,cmd);
                    bound_texture=texture;
                }

                wi::graphics::Rect scissor{};
                scissor.left = static_cast<int32_t>(x1);
                scissor.top = static_cast<int32_t>(y1);
                scissor.right = static_cast<int32_t>(x2);
                scissor.bottom = static_cast<int32_t>(y2);
                device_->BindScissorRects(1, &scissor, cmd);
                device_->DrawIndexed(
                    pcmd->ElemCount,
                    pcmd->IdxOffset + global_idx_offset,
                    static_cast<int32_t>(pcmd->VtxOffset) + global_vtx_offset,
                    cmd);
            }
        }
        global_idx_offset += static_cast<uint32_t>(cl->IdxBuffer.Size);
        global_vtx_offset += static_cast<int32_t>(cl->VtxBuffer.Size);
    }

    // Restore full-viewport scissor so any subsequent Wicked overlay passes aren't clipped.
    wi::graphics::Rect full_scissor{};
    full_scissor.left = 0;
    full_scissor.top = 0;
    full_scissor.right = static_cast<int32_t>(fb_w);
    full_scissor.bottom = static_cast<int32_t>(fb_h);
    device_->BindScissorRects(1, &full_scissor, cmd);
}

bool ImGuiWickedBackend::want_capture_mouse() const {
    return initialized_ && ImGui::GetIO().WantCaptureMouse;
}

bool ImGuiWickedBackend::captures_pointer_at(POINT position) const {
    return initialized_ && ui::captures_pointer_at({float(position.x), float(position.y)});
}

bool ImGuiWickedBackend::want_capture_keyboard(WPARAM key, bool editing) const {
    if (!initialized_ || !ImGui::GetIO().WantCaptureKeyboard) return false;
    // Keyboard navigation alone captures input whenever a dock has focus.
    // Keep workspace shortcuts usable while preserving text edits and menus.
    if (ImGui::IsAnyItemActive() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) return true;
    if (editing && key == VK_ESCAPE) return false;
    if (key == VK_F5 || key == VK_F6 || key == VK_F7 || key == VK_F9) return false;
    const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (!ctrl && key=='F' && !ImGui::GetIO().WantTextInput) return false;
    return !(ctrl && (key == 'S' || key == 'O' || key == 'Z' || key == 'Y'));
}

bool ImGuiWickedBackend::want_text_input() const {
    return initialized_ && ImGui::GetIO().WantTextInput;
}

bool ImGuiWickedBackend::load_shaders_and_pso(const std::filesystem::path& shader_dir) {
    const auto vs_bytes = read_binary_file(shader_dir / "imgui_vs.cso");
    const auto ps_bytes = read_binary_file(shader_dir / "imgui_ps.cso");
    if (!device_->CreateShader(wi::graphics::ShaderStage::VS, vs_bytes.data(), vs_bytes.size(), &vs_)) return false;
    if (!device_->CreateShader(wi::graphics::ShaderStage::PS, ps_bytes.data(), ps_bytes.size(), &ps_)) return false;

    input_layout_.elements = {
        {"POSITION", 0, wi::graphics::Format::R32G32_FLOAT, 0, static_cast<uint32_t>(offsetof(ImDrawVert, pos)),
         wi::graphics::InputClassification::PER_VERTEX_DATA},
        {"TEXCOORD", 0, wi::graphics::Format::R32G32_FLOAT, 0, static_cast<uint32_t>(offsetof(ImDrawVert, uv)),
         wi::graphics::InputClassification::PER_VERTEX_DATA},
        {"COLOR", 0, wi::graphics::Format::R8G8B8A8_UNORM, 0, static_cast<uint32_t>(offsetof(ImDrawVert, col)),
         wi::graphics::InputClassification::PER_VERTEX_DATA},
    };

    blend_state_ = {};
    blend_state_.render_target[0].blend_enable = true;
    blend_state_.render_target[0].src_blend = wi::graphics::Blend::SRC_ALPHA;
    blend_state_.render_target[0].dest_blend = wi::graphics::Blend::INV_SRC_ALPHA;
    blend_state_.render_target[0].blend_op = wi::graphics::BlendOp::ADD;
    blend_state_.render_target[0].src_blend_alpha = wi::graphics::Blend::ONE;
    blend_state_.render_target[0].dest_blend_alpha = wi::graphics::Blend::INV_SRC_ALPHA;
    blend_state_.render_target[0].blend_op_alpha = wi::graphics::BlendOp::ADD;
    blend_state_.render_target[0].render_target_write_mask = wi::graphics::ColorWrite::ENABLE_ALL;

    rasterizer_state_ = {};
    rasterizer_state_.fill_mode = wi::graphics::FillMode::SOLID;
    rasterizer_state_.cull_mode = wi::graphics::CullMode::NONE;
    rasterizer_state_.depth_clip_enable = false;

    depth_stencil_state_ = {};
    depth_stencil_state_.depth_enable = false;
    depth_stencil_state_.stencil_enable = false;

    wi::graphics::PipelineStateDesc pdesc{};
    pdesc.vs = &vs_;
    pdesc.ps = &ps_;
    pdesc.il = &input_layout_;
    pdesc.bs = &blend_state_;
    pdesc.rs = &rasterizer_state_;
    pdesc.dss = &depth_stencil_state_;
    pdesc.pt = wi::graphics::PrimitiveTopology::TRIANGLELIST;
    if (!device_->CreatePipelineState(&pdesc, &pso_)) return false;

    wi::graphics::SamplerDesc sdesc{};
    sdesc.filter = wi::graphics::Filter::MIN_MAG_MIP_LINEAR;
    sdesc.address_u = wi::graphics::TextureAddressMode::CLAMP;
    sdesc.address_v = wi::graphics::TextureAddressMode::CLAMP;
    sdesc.address_w = wi::graphics::TextureAddressMode::CLAMP;
    return device_->CreateSampler(&sdesc, &sampler_);
}

bool ImGuiWickedBackend::upload_font_atlas() {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    if (!pixels || width <= 0 || height <= 0) return false;

    wi::graphics::TextureDesc tdesc{};
    tdesc.width = static_cast<uint32_t>(width);
    tdesc.height = static_cast<uint32_t>(height);
    tdesc.mip_levels = 1;
    tdesc.array_size = 1;
    tdesc.format = wi::graphics::Format::R8G8B8A8_UNORM;
    tdesc.bind_flags = wi::graphics::BindFlag::SHADER_RESOURCE;
    tdesc.layout = wi::graphics::ResourceState::SHADER_RESOURCE;

    wi::graphics::SubresourceData init{};
    init.data_ptr = pixels;
    init.row_pitch = static_cast<uint32_t>(width) * 4u;
    if (!device_->CreateTexture(&tdesc, &init, &font_texture_)) return false;

    io.Fonts->SetTexID(reinterpret_cast<ImTextureID>(&font_texture_));
    return true;
}

void ImGuiWickedBackend::apply_cad_theme(float dpi_scale) {
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 5.0f;
    s.FrameRounding = 4.0f;
    s.TabRounding = 4.0f;
    s.PopupRounding = 4.0f;
    s.ScrollbarRounding = 4.0f;
    s.GrabRounding = 3.0f;
    s.WindowPadding = ImVec2(9.0f, 8.0f);
    s.FramePadding = ImVec2(7.0f, 4.0f);
    s.ItemSpacing = ImVec2(7.0f, 5.0f);
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize = 1.0f;
    if (dpi_scale > 1.0f) {
        s.ScaleAllSizes(dpi_scale);
    }

    auto* c = s.Colors;
    c[ImGuiCol_WindowBg]         = ImVec4(0.08f, 0.11f, 0.15f, 0.94f);
    c[ImGuiCol_ChildBg]          = ImVec4(0.07f, 0.10f, 0.13f, 0.90f);
    c[ImGuiCol_PopupBg]          = ImVec4(0.09f, 0.13f, 0.18f, 0.98f);
    c[ImGuiCol_Border]           = ImVec4(0.20f, 0.30f, 0.40f, 0.65f);
    c[ImGuiCol_FrameBg]          = ImVec4(0.12f, 0.18f, 0.24f, 1.00f);
    c[ImGuiCol_FrameBgHovered]   = ImVec4(0.17f, 0.25f, 0.34f, 1.00f);
    c[ImGuiCol_FrameBgActive]    = ImVec4(0.20f, 0.33f, 0.42f, 1.00f);
    c[ImGuiCol_TitleBg]          = ImVec4(0.07f, 0.10f, 0.14f, 1.00f);
    c[ImGuiCol_TitleBgActive]    = ImVec4(0.10f, 0.16f, 0.22f, 1.00f);
    c[ImGuiCol_MenuBarBg]        = ImVec4(0.07f, 0.10f, 0.14f, 1.00f);
    c[ImGuiCol_Header]           = ImVec4(0.14f, 0.25f, 0.33f, 0.85f);
    c[ImGuiCol_HeaderHovered]    = ImVec4(0.18f, 0.36f, 0.44f, 0.95f);
    c[ImGuiCol_HeaderActive]     = ImVec4(0.21f, 0.45f, 0.52f, 1.00f);
    c[ImGuiCol_Button]           = ImVec4(0.14f, 0.24f, 0.33f, 1.00f);
    c[ImGuiCol_ButtonHovered]    = ImVec4(0.19f, 0.36f, 0.47f, 1.00f);
    c[ImGuiCol_ButtonActive]     = ImVec4(0.23f, 0.50f, 0.55f, 1.00f);
    c[ImGuiCol_Tab]              = ImVec4(0.10f, 0.15f, 0.21f, 1.00f);
    c[ImGuiCol_TabHovered]       = ImVec4(0.18f, 0.36f, 0.44f, 1.00f);
    c[ImGuiCol_TabSelected]      = ImVec4(0.16f, 0.32f, 0.40f, 1.00f);
    c[ImGuiCol_CheckMark]        = ImVec4(0.27f, 0.82f, 0.72f, 1.00f);
    c[ImGuiCol_SliderGrab]       = ImVec4(0.27f, 0.82f, 0.72f, 1.00f);
    c[ImGuiCol_DockingPreview]   = ImVec4(0.27f, 0.82f, 0.72f, 0.45f);
}

} // namespace genesis::ui
