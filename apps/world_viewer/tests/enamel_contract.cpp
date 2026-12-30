#include "studio_enamel.hpp"
#include "document.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>

// Use the PNG reader shipped with the renderer, without a graphics device.
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace {
using namespace genesis::ui;
namespace fs=std::filesystem;
void check(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
void rejected(const nlohmann::json& doc) {
    try {(void)Enamel::example(doc);}
    catch (const std::exception&) {return;}
    throw std::runtime_error("an invalid sample was accepted as an example");
}
void compare_pixels(const fs::path& file,const std::vector<uint32_t>& pixels) {
    std::ifstream stream(file,std::ios::binary);
    std::vector<unsigned char> bytes(std::istreambuf_iterator<char>(stream),{});
    int w{},h{},channels{};
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> png(
        stbi_load_from_memory(bytes.data(),int(bytes.size()),&w,&h,&channels,4),stbi_image_free);
    check(png && channels==4 && w==Enamel::side && h==Enamel::side &&
        pixels.size()==size_t(w)*h && std::memcmp(png.get(),pixels.data(),pixels.size()*4)==0,
        "example does not reproduce its packaged enamel");
}
} // namespace

void enamel_test(const std::filesystem::path& sources) {
    Studio s;
    s.load(sources);
    LinkagePanel panel;
    for (const auto* name:{"quill","wreath"}) {
        const auto folder=sources.parent_path()/"materials"/"enamel"/name;
        const auto doc=world::parse_strict_json(world::read_document(folder/"Folio.json"));
        const auto leaf=Enamel::example(doc);
        check(leaf.folio()==doc,"folio did not round trip");
        auto edited=doc;
        edited["input"]["torque_mnm"]=43;
        rejected(edited);
        auto parent=leaf;
        parent.view.parent="20260101-123415-111";
        rejected(parent.folio());
        auto project=leaf;
        project.recipe["is_example"]=false;
        project.view=project.view.bind(project.recipe);
        rejected(project.folio());
        const auto prior=s.current();
        const auto original=s.scene();
        AlbumStudy staged(s,leaf.view,leaf.recipe);
        const auto start=std::chrono::steady_clock::now();
        while (!staged.ready()) {
            check(std::chrono::steady_clock::now()-start<std::chrono::seconds(100),"enamel timeout");
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        const auto art=Enamel::collect(staged.candidate);
        check(art && art->last==leaf.view.sample && art->strokes.size()==3,"missing enamel strokes");
        const auto pixels=art->fire();
        compare_pixels(folder/"Enamel.png",pixels);
        check(original==s.scene() && s.current()==prior,"preview replaced the player's trial");
        staged.adopt(s);
        check(s.train_plan().example && s.album_parent(panel).empty() && s.question()==leaf.recipe &&
            s.imprint()==leaf.view.imprint && s.cursor==leaf.view.sample,"example lost its recipe, origin or time");
        const auto trial=s.current();
        s.cycle_imprint(true);
        check(s.current()==trial && Enamel::collect(s)->fire()!=pixels,"editing the glaze changed the trial or did nothing");
        s.undo(true);
        check(s.current()==trial && s.imprint()==leaf.view.imprint &&
            Enamel::collect(s)->fire()==pixels,"undo did not recover the original print");
    }
}
