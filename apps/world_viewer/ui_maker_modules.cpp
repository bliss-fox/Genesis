#include "ui_maker.hpp"
#include <misc/cpp/imgui_stdlib.h>
#include <windows.h>
#include <commdlg.h>
#include <utility>

namespace genesis::maker {
namespace {
using namespace ImGui;
std::string module_label(const fs::path& path) {
    const auto bytes=path.stem().stem().u8string();
    const std::string label(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    const auto sep=label.find("  ");
    return sep==std::string::npos?label:label.substr(sep+2)+"    "+label.substr(0,sep);
}
void modal_feedback(const Desk& d) {
    if (d.error && !d.notice.empty() && GetTime()<=d.until) wrap(d.notice,warm);
}
}

bool Desk::open_external(bool component) {
    std::array<wchar_t,32768> path{};
    OPENFILENAMEW picker{};
    const auto folder=fs::current_path()/"practice";
    picker.lStructSize=sizeof(picker);
    picker.hwndOwner=static_cast<HWND>(ImGui::GetMainViewport()->PlatformHandleRaw);
    picker.lpstrFile=path.data();
    picker.nMaxFile=DWORD(path.size());
    if (fs::is_directory(folder)) picker.lpstrInitialDir=folder.c_str();
    picker.lpstrTitle=component?L"装入组件副本":L"打开造物台作品";
    picker.lpstrFilter=component?
        L"造物台组件 (*.module.json)\0*.module.json\0JSON 文件 (*.json)\0*.json\0":
        L"造物台作品 (*.maker.json)\0*.maker.json\0JSON 文件 (*.json)\0*.json\0";
    picker.Flags=OFN_NOCHANGEDIR|OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_HIDEREADONLY|OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&picker)) {
        if (const auto code=CommDlgExtendedError()) throw std::runtime_error(std::format("无法打开文件选择窗口，错误码 {}",code));
        return false;
    }
    const auto file=fs::path(path.data());
    if (component) place(Module::read(open_document(file)));
    else open(file);
    return true;
}

void Desk::library_panel() {
    const auto u=area.em;
    wrap("将造好的部分收进组件箱，或装入一份独立副本。");
    const float w=split();
    BeginDisabled(plan().pieces.empty());
    if (button("保存为组件",true,w)) {collect();CloseCurrentPopup();}
    mark(Control::pack);
    EndDisabled();
    line();
    if (button("返回",false,w) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
    rule();text("我的组件",accent);
    if (modules.empty()) wrap("还没有组件。试试把自己搭好的零件和弹簧一起保存。");
    else {
        BeginChild("##partsBin",{0,std::min(11.f,2.46f*modules.size()+.84f)*u},ImGuiChildFlags_Borders);
        int index=0;
        for (const auto& file:modules) {
            PushID(++index);
            const auto label=module_label(file);
            if (button(label.c_str(),false,-1))
                action(*this,[&]{place(Module::read(open_document(file)));CloseCurrentPopup();});
            if (index==1) mark(Control::saved);
            hint(label.c_str());
            PopID();
        }
        EndChild();
    }
    if (button("从文件装入组件…",false,-1)) action(*this,[&]{if (open_external(true)) CloseCurrentPopup();});
    hint("选择其他文件夹中的 .module.json 文件，装入独立副本");
    rule();text("示例组件",gold);
    const auto row=[&](Control key,const char* name,const char* desc,Module(*recipe)()) {
        if (button(name,false,9.2f*u,2.2f*u))
            action(*this,[&]{place(recipe());CloseCurrentPopup();});
        mark(key);
        line();text(desc);
    };
    row(Control::feed,"棘条进给器","偏心轮推动 · 断电后留在齿位",Module::feed);
    row(Control::eject,"蓄力弹射器","卡扣释放 · 弹簧推出方形工件",Module::eject);
    row(Control::receiver,"接料台","工件撞上挡板 · 棘条记录行程",Module::catch_slide);
    rule();
    if (button("打开示例 · 三段接力",false,-1))
        action(*this,[&]{replace(Plan::relay());CloseCurrentPopup();});
    wrap("在底板上点一下放置。选输出件按 W，再点另一组件的滑块或转轴，设置联动释放。");
    modal_feedback(*this);
}

void Desk::packing_panel() {
    const auto& p=plan();
    const auto u=area.em;
    SetNextItemWidth(-1);
    InputTextWithHint("##moduleName","给这个组件起个名字",&pack.name);
    mark(Control::name);
    if (button("全部零件",false,split())) {
        pack.ids=p.all();
        if (!pack.ids.empty()) {pack.inlet=pack.ids.front();pack.outlet=pack.ids.back();}
    }
    line();
    const auto* group=p.group_of(selected);
    BeginDisabled(!group && !p.find(selected));
    if (button(group?"当前组件":"当前零件",false,-1)) {
        pack.ids=group?group->members:std::vector<Id>{selected};
        pack.inlet=group?group->inlet:selected;
        pack.outlet=group?group->outlet:selected;
    }
    EndDisabled();
    const auto h=std::min(14.f*u,(p.pieces.size()*1.92f+2.45f)*u);
    if (BeginTable("##pack",4,ImGuiTableFlags_RowBg|ImGuiTableFlags_ScrollY|ImGuiTableFlags_BordersInnerH,{0,h})) {
        TableSetupColumn("选用",ImGuiTableColumnFlags_WidthFixed,3.4f*u);
        TableSetupColumn("零件",ImGuiTableColumnFlags_WidthStretch);
        TableSetupColumn("输入",ImGuiTableColumnFlags_WidthFixed,3.5f*u);
        TableSetupColumn("输出",ImGuiTableColumnFlags_WidthFixed,3.5f*u);
        TableSetupScrollFreeze(0,1);TableHeadersRow();
        for (const auto& part:p.pieces) {
            PushID(part.id);
            bool on=std::ranges::find(pack.ids,part.id)!=pack.ids.end();
            TableNextColumn();
            if (Checkbox("##include",&on)) {
                if (on) pack.ids.push_back(part.id);
                else {
                    std::erase(pack.ids,part.id);
                    if (pack.inlet==part.id) pack.inlet=0;
                    if (pack.outlet==part.id) pack.outlet=0;
                }
            }
            TableNextColumn();
            text(part.name+(part.sample?"  · 示例":""),on?fg:dim);
            BeginDisabled(!on);
            TableNextColumn();
            if (RadioButton("##in",pack.inlet==part.id)) pack.inlet=pack.inlet==part.id?0:part.id;
            TableNextColumn();
            if (RadioButton("##out",pack.outlet==part.id)) pack.outlet=pack.outlet==part.id?0:part.id;
            EndDisabled();
            PopID();
        }
        EndTable();
    }
    wrap("输入与输出是可选的连接标记。保留内部弹簧、底板挂点、动力与止动。运行条件和目标沿用装入时的底板。");
    Checkbox("仅在副本中断开跨出选区的弹簧和联动",&pack.detach);
    if (pack.detach) wrap("失去触发件的卡扣将一直保持，装入后可以重新连线。",gold);
    const float width=split();
    BeginDisabled(pack.ids.empty());
    if (button("收入组件箱",true,width)) action(*this,[&]{save_module();CloseCurrentPopup();});
    mark(Control::save_pack);
    EndDisabled();line();
    if (button("取消",false,width) || IsKeyPressed(ImGuiKey_Escape)) CloseCurrentPopup();
    modal_feedback(*this);
}

void Desk::placement_panel() {
    const auto& m=*pending;
    title("放置组件",accent);
    gap();wrap(m.name,fg);
    text(std::format("{} 个零件   {} 根弹簧",m.layout.pieces.size(),m.layout.springs.size()),dim);
    if (m.inlet) wrap("输入 · "+m.layout.find(m.inlet)->name);
    if (m.outlet) wrap("输出 · "+m.layout.find(m.outlet)->name);
    rule();
    wrap("移动到空白位置，单击底板装入整组。底板挂点会一起移动。",fg);
    if (button("左右镜像    M",false,-1)) pending->mirror();
    rule();text("按中心坐标放置",dim);
    const auto coord=[](const char* id,const char* format,double& v,double limit) {
        const double min=-limit;
        ImGui::SetNextItemWidth(-1);
        ImGui::DragScalar(id,ImGuiDataType_Double,&v,.5f,&min,&limit,format,ImGuiSliderFlags_AlwaysClamp);
        hint("双击输入坐标，底板中心为原点");
    };
    coord("##X","X    %.2f mm",placement.x,Plan::half_x);
    coord("##Y","Y    %.2f mm",placement.y,Plan::half_y);
    if (button("按坐标装入",true,-1)) {action(*this,[&]{insert(placement);});return;}
    if (button("取消放置    Esc",false,-1)) choose(Tool::select);
}

void Desk::wire_panel() {
    const auto* p=plan().find(wire_source);
    if (!p) {choose(Tool::select);return;}
    title("联动释放",accent);
    wrap("触发件 · "+p->name,fg);
    const bool turn=p->mount==Mount::pivot;
    text(turn?"转过这个角度":"移动这段距离",dim);
    SetNextItemWidth(-1);
    const double limit=turn?3600.:260.,lo=-limit;
    DragScalar("##threshold",ImGuiDataType_Double,&wire_at,turn?.5f:.1f,&lo,&limit,turn?"%.1f°":"%.1f mm",
               ImGuiSliderFlags_AlwaysClamp);
    mark(Control::wire_value);
    hint("双击输入，负值表示反向");
    wrap("点另一个滑块或转轴。它会在触发件到位时解除止动，替换原释放条件。没有止动时自动加上起点卡扣。");
    rule();
    for (const auto& body:plan().pieces) if (body.mobile() && body.id!=p->id) {
        PushID(body.id);
        if (button(("释放  "+body.name).c_str(),false,-1)) {
            const auto id=body.id;
            action(*this,[&]{finish_wire(id);});
            PopID();return;
        }
        PopID();
    }
    if (button("取消连线",false,-1)) choose(Tool::select);
}

void Desk::group_panel(const Group& g) {
    const auto& layout=plan();
    wrap(g.name,accent);
    text(std::format("独立副本 · {} 个零件",g.members.size()),dim);
    wrap("在画面中拖动整组。点下方零件可单独调整。");
    gap();
    for (const auto member:g.members) {
        PushID(member);
        const auto& p=*layout.find(member);
        auto name=p.name;
        if (g.inlet==member) name+="  · 输入";
        if (g.outlet==member) name+="  · 输出";
        if (Selectable(name.c_str(),member==selected)) {select(member);group_view=false;}
        PopID();
    }
    rule();
    const auto* out=layout.find(g.outlet);
    if (out && out->mobile() && button("用输出件触发联动",true,-1)) {start_wire(g.outlet);return;}
    if (out && button("从输出件连接弹簧",false,-1)) {
        choose(Tool::spring);group_view=false;hook=End{out->id,{}};return;
    }
    if (button("存为新组件",false,-1)) collect(&g);
    if (button("拆分为零件",false,-1)) {
        auto p=book->draft();
        std::erase_if(p.groups,[&](const auto& item){return item.id==g.id;});
        if (change(std::move(p),selected)) {group_view=false;say("已拆分 · 连接和动力保持原状。");}
        return;
    }
    if (button("移除整组",false,-1)) {
        auto p=book->draft();
        for (auto id:g.members) p.erase(id);
        if (change(std::move(p),0)) say("已移除组件 · Ctrl+Z 可撤销。");
    }
}
} // namespace genesis::maker
