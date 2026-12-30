#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "WickedEngine.h"

#include <imgui.h>
#include <implot.h>
#include <filesystem>

namespace genesis::ui {

class ImGuiWickedBackend {
public:
    ImGuiWickedBackend() = default;
    ~ImGuiWickedBackend();
    ImGuiWickedBackend(const ImGuiWickedBackend&) = delete;
    ImGuiWickedBackend& operator=(const ImGuiWickedBackend&) = delete;

    bool init(HWND hwnd, wi::graphics::GraphicsDevice* device, const std::filesystem::path& runtime_dir,
              float dpi_scale, bool skip_system_cjk_font);
    void shutdown();
    bool is_initialized() const { return initialized_; }
    const char* font_source() const { return font_source_; }

    // Call from Win32 WndProc before application input handling.
    LRESULT wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    void new_frame(float physical_w, float physical_h);
    void render(wi::graphics::CommandList cmd);

    bool want_capture_mouse() const;
    bool captures_pointer_at(POINT position) const;
    bool want_capture_keyboard(WPARAM key, bool editing) const;
    bool want_text_input() const;

private:
    bool load_shaders_and_pso(const std::filesystem::path& shader_dir);
    bool upload_font_atlas();
    void apply_cad_theme(float dpi_scale);

    bool initialized_ = false;
    bool clear_keys_before_frame_ = false;
    HWND hwnd_ = nullptr;
    wi::graphics::GraphicsDevice* device_ = nullptr;
    const char* font_source_ = "";
    ImVector<ImWchar> glyph_ranges_; // ImGui retains the range data with its font configuration.
    ImVector<ImWchar> heading_ranges_;
    wi::graphics::Shader vs_;
    wi::graphics::Shader ps_;
    wi::graphics::InputLayout input_layout_;
    wi::graphics::BlendState blend_state_;
    wi::graphics::RasterizerState rasterizer_state_;
    wi::graphics::DepthStencilState depth_stencil_state_;
    wi::graphics::PipelineState pso_;
    wi::graphics::Sampler sampler_;
    wi::graphics::Texture font_texture_;
};

} // namespace genesis::ui
