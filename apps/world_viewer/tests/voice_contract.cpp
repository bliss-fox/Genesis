#include "studio_actions.hpp"
#include "studio_voice.hpp"
#include <windows.h>
#include <sapi.h>
#include <wrl/client.h>
#include <format>
#include <iostream>
#include <set>

namespace {
using Microsoft::WRL::ComPtr;
using namespace genesis::ui;
void checked(HRESULT result) {
    if (FAILED(result)) throw std::runtime_error(std::format("SAPI fixture 0x{:08X}",ULONG(result)));
}
struct Apartment {
    Apartment(){checked(CoInitializeEx(nullptr,COINIT_MULTITHREADED));}
    ~Apartment(){CoUninitialize();}
};

// No microphone, speaker, files or provider. Windows synthesizes a phrase
// into a finite memory stream for an opt-in end-to-end recognizer check.
std::vector<int16_t> synthesize(const wchar_t* words) {
    Apartment com;
    ComPtr<ISpObjectTokenCategory> category;
    checked(CoCreateInstance(CLSID_SpObjectTokenCategory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&category)));
    checked(category->SetId(SPCAT_VOICES,FALSE));
    ComPtr<IEnumSpObjectTokens> tokens;
    checked(category->EnumTokens(L"Vendor=Microsoft;Language=804",nullptr,&tokens));
    ComPtr<ISpObjectToken> voice;
    ULONG got{};
    if (tokens->Next(1,&voice,&got)!=S_OK) throw std::runtime_error("Chinese desktop TTS unavailable");
    ComPtr<IStream> pcm;
    checked(CreateStreamOnHGlobal(nullptr,TRUE,&pcm));
    ComPtr<ISpStream> stream;
    checked(CoCreateInstance(CLSID_SpStream,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&stream)));
    WAVEFORMATEX format{WAVE_FORMAT_PCM,1,16000,32000,2,16,0};
    checked(stream->SetBaseStream(pcm.Get(),SPDFID_WaveFormatEx,&format));
    ComPtr<ISpVoice> speaker;
    checked(CoCreateInstance(CLSID_SpVoice,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&speaker)));
    checked(speaker->SetOutput(stream.Get(),FALSE));
    checked(speaker->SetVoice(voice.Get()));
    checked(speaker->Speak(words,SPF_IS_NOT_XML,nullptr));
    STATSTG stat{};
    checked(pcm->Stat(&stat,STATFLAG_NONAME));
    if (stat.cbSize.QuadPart==0 || stat.cbSize.QuadPart>192000)
        throw std::runtime_error("empty/oversized speech fixture");
    std::vector<int16_t> samples(size_t(stat.cbSize.QuadPart/2));
    checked(pcm->Seek({},STREAM_SEEK_SET,nullptr));
    checked(pcm->Read(samples.data(),ULONG(samples.size()*2),&got));
    if (got!=samples.size()*2) throw std::runtime_error("truncated speech fixture");
    return samples;
}
} // namespace

void voice_test(const std::filesystem::path& sources,bool sound) {
    using namespace genesis::ui;
    Studio s;
    s.load(sources);
    for (auto scene:studio_scenes) {
        s.select(scene);
        s.cancel();
        std::set<std::wstring> spoken;
        const auto list=voice_phrases(scene);
        for (const auto& item:list) {
            const auto proposal=local_proposal(s,item.command);
            if ((scene==Scene::train || scene==Scene::rose) && item.command.find("齿纸轮")!=std::string::npos) {
                StudioPlan plan{{Intent::paper_gear,scene,item.command.starts_with("装三十")?30:45}};
                if (item.command.ends_with("首个周期")) plan.push_back({Intent::first_cycle,Scene::train});
                if (proposal.actions!=plan || !proposal.complete())
                    throw std::runtime_error("paper wheel command changed the wrong machine");
            }
            if (scene==Scene::train) {
                const auto expect=[&](const char* phrase,StudioPlan steps) {
                    if (item.command==phrase && proposal.actions!=steps)
                        throw std::runtime_error("wrong workshop command: "+item.command);
                };
                expect("对比起转",{{Intent::spinup,scene}});
                expect("22 齿惰轮",{{Intent::choose,scene,4}});
                expect("36 齿惰轮",{{Intent::choose,scene,5}});
                expect("接一个齿轮，然后启动",{{Intent::gear_change,scene,int(GearTool::extend)},{Intent::solve,scene}});
                expect("装一个滑块，然后启动",{slide_step(SlideTool::mount),{Intent::solve,scene}});
                expect("拆下滑块，然后启动，然后对比起转",{slide_step(SlideTool::remove),{Intent::solve,scene},{Intent::spinup,scene}});
                expect("连杆长 100 毫米",{slide_step(SlideTool::rod,100)});
                expect("第三根辐条",{slide_step(SlideTool::spoke,3)});
                expect("让它够到灯",{slide_step(SlideTool::reach)});
                expect("上一次亮灯",{slide_step(SlideTool::prior_hit)});
                expect("下一次亮灯",{slide_step(SlideTool::next_hit)});
                expect("灯放在 120 毫米",{slide_step(SlideTool::clip_lamp,1200)});
                expect("曲柄滑块，然后灯夹在最远刻度",{{Intent::choose,scene,7},slide_step(SlideTool::end_lamp)});
                expect("换成 24 齿",{{Intent::gear_change,scene,int(GearTool::size),24}});
                expect("这里装电机",{{Intent::gear_change,scene,int(GearTool::power)}});
                expect("电机反转",{{Intent::gear_change,scene,int(GearTool::reverse)}});
            }
            if ((!proposal.draft && proposal.actions.empty()) || !proposal.pending.empty() ||
                !spoken.insert(item.spoken).second)
                throw std::runtime_error("unrecognized or duplicate phrase: "+item.command);
        }
    }
    const auto phrases=voice_phrases(Scene::rose);
    std::vector<int16_t> samples(16000);
    std::stop_source stop;
    stop.request_stop();
    if (!decode_phrase(samples,phrases,stop.get_token()).empty()) throw std::runtime_error("cancelled speech accepted");
    try {
        (void)decode_phrase(samples,phrases);
        throw std::runtime_error("silence accepted");
    } catch (const std::invalid_argument&) {}
    if (!sound) return;
    int wrong=0;
    int checked_count=0;
    for (const auto scene:studio_scenes) {
        const auto list=voice_phrases(scene);
        for (const auto& item:list) {
            ++checked_count;
            try {
                const auto command=decode_phrase(synthesize(item.spoken.c_str()),list);
                if (command!=item.command) {
                    std::cout<<scene_name(scene)<<" "<<item.command<<" -> "<<command<<std::endl;
                    ++wrong;
                }
            } catch (const std::exception& error) {
                std::cout<<scene_name(scene)<<" "<<item.command<<" "<<error.what()<<std::endl;
                ++wrong;
            }
        }
    }
    std::cout<<checked_count-wrong<<"/"<<checked_count<<" spoken phrases"<<std::endl;
    if (wrong) throw std::runtime_error("recognition did not match the spoken command");
}
