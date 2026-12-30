#include "studio_voice.hpp"
#include "studio.hpp"
#include <windows.h>
#include <mmsystem.h>
#include <sapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <format>
#include <memory>
#include <stdexcept>

namespace genesis::ui {
namespace {
using Microsoft::WRL::ComPtr;
constexpr ULONG rate=16000,limit=6*rate;
constexpr LANGID chinese=0x804;
WAVEFORMATEX pcm() {return {WAVE_FORMAT_PCM,1,rate,rate*2,2,16,0};}

void check(HRESULT hr,const char* step) {
    if (FAILED(hr)) throw std::runtime_error(std::format("{}失败（0x{:08X}）。",step,ULONG(hr)));
}

struct Apartment {
    Apartment() {check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"初始化本机语音");}
    ~Apartment() {CoUninitialize();}
};

ComPtr<ISpObjectToken> desktop_recognizer() {
    ComPtr<ISpObjectTokenCategory> category;
    check(CoCreateInstance(CLSID_SpObjectTokenCategory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&category)),
        "读取本机语音引擎");
    check(category->SetId(SPCAT_RECOGNIZERS,FALSE),"打开 Windows 识别器目录");
    ComPtr<IEnumSpObjectTokens> list;
    check(category->EnumTokens(L"Vendor=Microsoft;Language=804",nullptr,&list),"查找简体中文语音识别器");
    ComPtr<ISpObjectToken> token;
    ULONG found{};
    if (list->Next(1,&token,&found)!=S_OK || !token)
        throw std::runtime_error("未找到 Windows 简体中文桌面语音识别器。可用 Enter 输入指令。");
    return token;
}

ComPtr<ISpStream> input_stream(std::span<const int16_t> samples) {
    ComPtr<IStream> memory;
    check(CreateStreamOnHGlobal(nullptr,TRUE,&memory),"分配语音缓冲区");
    const auto write=[&](const void* buffer,ULONG size) {
        ULONG written{};
        check(memory->Write(buffer,size,&written),"填充语音缓冲区");
        if (written!=size) throw std::runtime_error("语音缓冲区未写完整。");
    };
    // End-of-utterance silence is local. The recognizer gets only this
    // finite memory stream and never selects the default audio input.
    const std::array<int16_t,rate/2> quiet{};
    write(quiet.data(),rate/8*2);
    write(samples.data(),ULONG(samples.size_bytes()));
    write(quiet.data(),ULONG(quiet.size()*2));
    check(memory->Seek({},STREAM_SEEK_SET,nullptr),"定位语音片段");
    ComPtr<ISpStream> stream;
    check(CoCreateInstance(CLSID_SpStream,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&stream)),"创建本地语音流");
    auto format=pcm();
    check(stream->SetBaseStream(memory.Get(),SPDFID_WaveFormatEx,&format),"设置语音格式");
    return stream;
}

// Buffer ownership ends before the worker hands any samples to SAPI.
struct Recording {
    HWAVEIN handle{};
    WAVEHDR header{};
    std::vector<int16_t> data=std::vector<int16_t>(limit);
    ~Recording() {
        if (!handle) return;
        waveInReset(handle);
        if (header.dwFlags & WHDR_PREPARED) waveInUnprepareHeader(handle,&header,sizeof(header));
        waveInClose(handle);
    }
    static void verify(MMRESULT status) {
        if (status!=MMSYSERR_NOERROR)
            throw std::runtime_error(std::format("无法录音（{}）。请检查麦克风设备和权限。",status));
    }
    void open() {
        auto format=pcm();
        verify(waveInOpen(&handle,WAVE_MAPPER,&format,0,0,CALLBACK_NULL));
        header.lpData=reinterpret_cast<LPSTR>(data.data());
        header.dwBufferLength=DWORD(data.size()*sizeof(data[0]));
        verify(waveInPrepareHeader(handle,&header,sizeof(header)));
        verify(waveInAddBuffer(handle,&header,sizeof(header)));
    }
    std::vector<int16_t> finish() {
        verify(waveInStop(handle));
        verify(waveInReset(handle));
        verify(waveInUnprepareHeader(handle,&header,sizeof(header)));
        verify(waveInClose(handle));
        handle=nullptr;
        data.resize(header.dwBytesRecorded/sizeof(data[0]));
        return std::move(data);
    }
};
} // namespace

std::vector<Phrase> voice_phrases(Scene scene) {
    std::vector<Phrase> list{
        {L"打开机械燕","打开机械燕"},{L"打开齿轮台","打开齿轮台"},{L"打开绘图机","打开绘图机"},{L"打开发动机","打开发动机"},{L"打开重力摆","打开重力摆"},
        {L"打开双摆","打开双摆"},{L"打开雨刷","打开雨刷"},{L"打开草图","打开草图"},
        {L"画个三连摆","画个三连摆"},{L"画个分叉摆","画个分叉摆"},
        {L"画一笔找机器","画一笔找机器"},{L"拿起铅笔","拿起铅笔"},
        {L"暂停播放","暂停播放"},{L"继续播放","继续播放"},{L"从头播放","从头播放"},
        {L"撤销","撤销"},{L"重做","重做"},{L"零件清单","零件清单"},{L"这个版本留下来","这个版本留下来"}
    };
    const auto add=[&](std::initializer_list<Phrase> group){list.insert(list.end(),group);};
    if (scene==Scene::bird || scene==Scene::train || scene==Scene::engine || scene==Scene::rose)
        add({{L"拆开看看","拆开看看"},{L"合回去","合回去"},{L"换墨色","换墨色"},
            {L"换成一支笔","换成一支笔"},{L"换成三支笔","换成三支笔"},{L"展开画纸","展开画纸"},
            {L"回到机器","回到机器"},{L"画完整幅","画完整幅"}});
    if (scene==Scene::bird || scene==Scene::train || scene==Scene::engine)
        add({{L"装画笔","装画笔"},{L"收起画笔","收起画笔"},{L"换张纸","换张纸"},
            {L"截一段笔迹","截一段笔迹"},{L"恢复整段","恢复整段"},{L"套印六次","套印六次"},
            {L"套印九次","套印九次"},{L"套印十二次","套印十二次"},{L"恢复原笔迹","恢复原笔迹"},
            {L"用这个零件画画","用这个零件画画"},{L"纸夹在这个零件上","纸夹在这个零件上"}});
    if (scene==Scene::rose || scene==Scene::train)
        add({{L"装三十齿纸轮","装三十齿纸轮"},{L"装四十五齿纸轮","装四十五齿纸轮"},
            {L"装三十齿纸轮然后看首个周期","装三十齿纸轮，然后看首个周期"},
            {L"装四十五齿纸轮然后看首个周期","装四十五齿纸轮，然后看首个周期"}});
    if (scene==Scene::train) add({{L"看首个周期","看首个周期"}});
    switch (scene) {
    case Scene::rose:
        add({{L"画三瓣花","画三瓣花"},{L"画四瓣花","画四瓣花"},{L"画五瓣花","画五瓣花"},
            {L"画七瓣花","画七瓣花"},{L"画八瓣花","画八瓣花"},{L"画九瓣花","画九瓣花"},
            {L"画十一瓣花","画十一瓣花"},{L"画十三瓣花","画十三瓣花"},{L"画十六瓣花","画十六瓣花"},
            {L"画十九瓣花","画十九瓣花"},{L"画二十一瓣花","画二十一瓣花"},{L"画三十五瓣花","画三十五瓣花"},
            {L"切换画纸","切换画纸"},{L"完整图案","完整图案"}});
        break;
    case Scene::bird:
        add({{L"用翼尖画画","用翼尖画画"},{L"用左轮画画","用左轮画画"},
            {L"纸夹在左轮","纸夹在左轮"},{L"纸夹在燕身","纸夹在燕身"},
            {L"用翼尖画画然后套印六次","用翼尖画画，然后套印六次"}});
        add({{L"看翼尖轨迹","看翼尖轨迹"},{L"最大翼角","最大翼角"},{L"电机反转","电机反转"},
            {L"翼板拉长一点","翼板拉长一点"},{L"翅膀缩短一点","翅膀缩短一点"},{L"对比双翼","对比双翼"},
            {L"翼尖横距一百九十毫米","翼尖横距 190 毫米"},
            {L"翼尖横距一百五十毫米","翼尖横距 150 毫米"},
            {L"偏心距八毫米","偏心距 8 毫米"},{L"偏心距十毫米","偏心距 10 毫米"},{L"偏心距十二毫米","偏心距 12 毫米"}});
        break;
    case Scene::train:
        add({{L"用这只轮画画","用这只轮画画"},{L"纸夹在底板","纸夹在底板"},
            {L"曲柄滑块","曲柄滑块"},{L"装上滑块","装上滑块"},{L"拆下滑块","拆下滑块"},
            {L"用滑块画画","用滑块画画"},{L"用连杆画画","用连杆画画"},{L"纸夹在滑块","纸夹在滑块"},
            {L"滑块最远点","滑块最远点"},{L"滑块最近点","滑块最近点"},
            {L"上一次亮灯","上一次亮灯"},{L"下一次亮灯","下一次亮灯"},
            {L"让它够到灯","让它够到灯"},{L"灯夹在最远刻度","灯夹在最远刻度"},
            {L"灯放在一百毫米","灯放在 100 毫米"},{L"灯放在一百二十毫米","灯放在 120 毫米"},
            {L"曲柄滑块然后灯夹在最远刻度","曲柄滑块，然后灯夹在最远刻度"},
            {L"连杆长一百毫米","连杆长 100 毫米"},{L"第三根辐条","第三根辐条"},
            {L"装一个滑块然后启动","装一个滑块，然后启动"},
            {L"拆下滑块然后启动然后对比起转","拆下滑块，然后启动，然后对比起转"}});
        add({{L"燕翼对轮","燕翼对轮"},{L"装上双翼","装上双翼"},{L"换成三十二齿","换成 32 齿"},
            {L"接一个三十二齿轮","接一个 32 齿轮"},{L"新底板","新底板"},{L"继续布置","继续布置"},{L"接一个齿轮","接一个齿轮"},
            {L"换成二十四齿","换成 24 齿"},{L"换成三十六齿","换成 36 齿"},
            {L"这里装电机","这里装电机"},{L"这里装负载","这里装负载"},{L"电机反转","电机反转"},
            {L"装上双针","装上双针"},{L"交换横纵轴","交换横纵轴"},{L"换回普通笔","换回普通笔"},
            {L"双针轮系","双针轮系"},
            {L"接一个齿轮然后启动","接一个齿轮，然后启动"},
            {L"二十二齿惰轮","22 齿惰轮"},{L"三十六齿惰轮","36 齿惰轮"},
            {L"启动轮系","启动轮系"},{L"对比起转","对比起转"},{L"两轮减速","两轮减速"},{L"分流轮系","分流轮系"}});
        break;
    case Scene::engine:
        add({{L"用活塞画画","用活塞画画"},{L"用连杆画画","用连杆画画"},{L"用飞轮带纸","用飞轮带纸"},
            {L"纸夹在机架","纸夹在机架"},{L"截取最后五十毫秒","截取最后 50 毫秒"}});
        add({{L"装上二十八齿输出轮","装上 28 齿输出轮"},{L"拆下输出轮","拆下输出轮"},{L"带这只轮去搭建","带这只轮去搭建"},
            {L"制动调到零点四","制动调到 0.4"},{L"松开制动","松开制动"},
            {L"看换阀分歧","看换阀分歧"},{L"推力一百三十牛","推力 130 N"},
            {L"减重孔半径六毫米","减重孔半径 6 毫米"},
            {L"接上二十八齿输出轮制动零点四再看换阀","接上 28 齿输出轮，然后制动调到 0.4，然后看换阀分歧"}});
        add({{L"比较推力","比较推力"},{L"第一次反转","第一次反转"},{L"最高转速","最高转速"},
            {L"推力六十牛","推力 60 N"},{L"推力七十五牛","推力 75 N"},{L"推力九十牛","推力 90 N"}});
        break;
    case Scene::sketch:
        add({{L"松手","松手"},{L"继续画","继续画"},{L"关掉电机","关掉电机"},{L"步长减半","步长减半"},
            {L"笔移到中点","笔移到中点"},{L"笔移到末端","笔移到末端"}});
        break;
    case Scene::pendulum:
        add({{L"比较杆长","比较杆长"},{L"第一次过线","第一次过线"},{L"换成三百二十毫米","杆长 320 mm"},
            {L"换成八十毫米","杆长 80 mm"},{L"从三十度松手","从 30 度松手"}});
        break;
    case Scene::wiper:
        add({{L"找最低档","找最低档"},{L"最差一段","最差一段"},{L"试中间值","试中间值"}});
        break;
    case Scene::pen:
        add({{L"笔移到中点","笔移到中点"},{L"笔移到末端","笔移到末端"},
            {L"笔尖最低点","笔尖最低点"},{L"从三十度松手","从 30 度松手"}});
        break;
    }
    return list;
}

std::string decode_phrase(std::span<const int16_t> samples,std::span<const Phrase> phrases,std::stop_token stop) {
    if (stop.stop_requested()) return {};
    if (samples.size()<rate/6 || samples.size()>limit || phrases.empty())
        throw std::invalid_argument("按住 V 说一句话，松开后确认。");
    if (std::ranges::none_of(samples,[](int16_t n){return std::abs(int(n))>=82;}))
        throw std::invalid_argument("没有听到声音，请靠近麦克风重试。");
    Apartment com;
    const auto token=desktop_recognizer();
    const auto stream=input_stream(samples);
    ComPtr<ISpRecognizer> recognizer;
    check(CoCreateInstance(CLSID_SpInprocRecognizer,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&recognizer)),
        "创建本地识别器");
    check(recognizer->SetRecognizer(token.Get()),"选择中文识别器");
    check(recognizer->SetRecoState(SPRST_INACTIVE),"准备语音识别");
    check(recognizer->SetInput(stream.Get(),TRUE),"读取本机语音片段");
    ComPtr<ISpRecoContext> context;
    check(recognizer->CreateRecoContext(&context),"创建识别上下文");
    check(context->SetNotifyWin32Event(),"启用语音事件");
    constexpr auto mask=SPFEI(SPEI_RECOGNITION)|SPFEI(SPEI_FALSE_RECOGNITION)|SPFEI(SPEI_END_SR_STREAM);
    check(context->SetInterest(mask,mask),"订阅语音事件");
    ComPtr<ISpRecoGrammar> grammar;
    check(context->CreateGrammar(1,&grammar),"创建本地指令表");
    check(grammar->ResetGrammar(chinese),"选择简体中文");
    for (size_t i=0;i<phrases.size();++i) {
        if (stop.stop_requested()) return {};
        SPSTATEHANDLE state{};
        const auto label=std::format(L"command{}",i+1);
        check(grammar->GetRule(label.c_str(),DWORD(i+1),SPRAF_TopLevel|SPRAF_Dynamic|SPRAF_Active,TRUE,&state),"添加本地指令");
        check(grammar->AddWordTransition(state,nullptr,phrases[i].spoken.c_str(),L" ",SPWT_LEXICAL,1.f,nullptr),
            "添加中文短语");
    }
    check(grammar->Commit(0),"启用本地指令表");
    check(grammar->SetGrammarState(SPGS_ENABLED),"启用中文语法");
    check(context->SetContextState(SPCS_ENABLED),"启用识别上下文");
    for (ULONG i=1;i<=phrases.size();++i) {
        const HRESULT enabled=grammar->SetRuleIdState(i,SPRS_ACTIVE);
        if (enabled!=S_OK) throw std::runtime_error(std::format("启用中文短语失败（0x{:08X}）。",ULONG(enabled)));
    }
    check(recognizer->SetRecoState(SPRST_ACTIVE),"开始本地识别");
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    bool complete=false,rejected=false;
    std::string match;
    while (!complete && !stop.stop_requested()) {
        if (std::chrono::steady_clock::now()>end) throw std::runtime_error("语音识别超时，未执行。");
        check(context->WaitForNotifyEvent(48),"等待语音识别");
        SPEVENT event{};
        ULONG count{};
        for (;;) {
            const auto received=context->GetEvents(1,&event,&count);
            check(received,"读取语音事件");
            if (received==S_FALSE || count==0) break;
            ComPtr<IUnknown> object;
            if (event.elParamType==SPET_LPARAM_IS_OBJECT && event.lParam)
                object.Attach(reinterpret_cast<IUnknown*>(event.lParam));
            if (event.eEventId==SPEI_END_SR_STREAM) {
                check(HRESULT(event.lParam),"完成本地语音识别");
                complete=true;
                break;
            }
            if (event.eEventId!=SPEI_RECOGNITION || !object || !match.empty() ||
                (event.wParam&(SPREF_Emulated|SPREF_FalseRecognition|SPREF_Hypothesis))) {
                rejected=true;
                continue;
            }
            ComPtr<ISpRecoResult> result;
            check(object.As(&result),"读取识别结果");
            SPPHRASE* phrase{};
            check(result->GetPhrase(&phrase),"读取本地指令");
            const std::unique_ptr<SPPHRASE,decltype(&CoTaskMemFree)> holder(phrase,CoTaskMemFree);
            const auto id=phrase->Rule.ulId;
            if (id<1 || id>phrases.size() || phrase->Rule.Confidence<SP_NORMAL_CONFIDENCE) rejected=true;
            else match=phrases[id-1].command;
        }
    }
    recognizer->SetRecoState(SPRST_INACTIVE_WITH_PURGE);
    if (stop.stop_requested()) return {};
    if (rejected || match.empty()) throw std::runtime_error("没听清一条完整指令，请按住 V 再说一次。");
    return match;
}

void VoiceSession::start(Scene scene,bool key) {
    if (busy()) return;
    from_key=key;
    result={};
    released=false;
    status=State::opening;
    worker=std::jthread([this,scene](std::stop_token stop) {
        try {
            if (!stop.stop_requested() && !released) {
                {
                    Apartment com;
                    (void)desktop_recognizer();
                }
                Recording mic;
                if (!stop.stop_requested() && !released) mic.open();
                if (!stop.stop_requested() && !released) {
                    Recording::verify(waveInStart(mic.handle));
                    status=State::listening;
                    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(6);
                    while (!stop.stop_requested() && !released && std::chrono::steady_clock::now()<end)
                        std::this_thread::sleep_for(std::chrono::milliseconds(7));
                    const bool reached_limit=!released && !stop.stop_requested();
                    const auto samples=mic.finish();
                    if (reached_limit) throw std::runtime_error("单句超过六秒，已停止录音，请说一句较短的指令。");
                    status=State::recognizing;
                    if (!stop.stop_requested()) result.command=decode_phrase(samples,voice_phrases(scene),stop);
                }
            }
            if (result.command.empty()) result.diagnostic="按住 V 说一句话，松开后确认。";
        } catch (const std::exception& e) {result.diagnostic=e.what();}
        status=State::done;
    });
}
void VoiceSession::release() {released=true;}
void VoiceSession::cancel() {worker.request_stop();}
std::optional<VoiceSession::Result> VoiceSession::poll() {
    if (state()!=State::done) return {};
    const bool aborted=worker.get_stop_token().stop_requested();
    worker.join();
    status=State::idle;
    if (aborted) {result={};return {};}
    return std::move(result);
}
VoiceSession::~VoiceSession() {cancel();}
} // namespace genesis::ui
